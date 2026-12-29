// SPDX-License-Identifier: GPL-2.0-only
// A link's telemetry (src/elrs_links.h): the flight mode and the battery put together from their chunks, of 5 bytes, or at an 8-channel rate of
// 10 and of 6 beside the link statistics; nothing kept when the rate changes; and a clock
// that is set back.
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

#include "../src/decode.h"
#include "../src/elrs_links.h"

using namespace studio::elrs;

namespace fpv {
static double g_now = 1000;
double now_s() { return g_now; }
} // namespace fpv

static int g_fail = 0;
#define CHECK(c)                                                 \
  do {                                                           \
    if (!(c)) {                                                  \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);   \
      g_fail++;                                                  \
    }                                                            \
  } while (0)

struct Air {
  fpv::ElrsLinks links;
  double t = 1000;
  int rate;
  explicit Air(int r) : rate(r) {}
  // one telemetry packet: a chunk's index and bytes, with link statistics or not
  void send(int k, const std::string &chunk, bool stats = false) {
    studio::elrs::Packet p;
    p.t = p.t_utc = t += 8.0 / rate;
    p.rate_hz = rate, p.seed = 0x1234, p.type = kTelemetry, p.ota = 3;
    if (mode_for(rate)->bytes == kFullBytes) {
      p.full[0] = static_cast<uint8_t>(kTelemetry | (stats ? 4 : 0) | k << 3);
      if (stats)
        p.full[1] = 40, p.full[3] = 99;
      std::memcpy(p.full + (stats ? 5 : 1), chunk.data(), chunk.size());
      from_full(p.full, p.bytes);
    } else {
      p.bytes[0] = kTelemetry, p.bytes[1] = static_cast<uint8_t>(k << 2 | (stats ? 1 : 2));
      if (stats)
        p.bytes[2] = 40, p.bytes[4] = 99;
      else
        std::memcpy(p.bytes + 2, chunk.data(), chunk.size());
    }
    links.add({p}, t, 80);
  }
  fpv::ElrsLink link() { return links.list().at(0); }
};

// CRSF's flight mode frame
static std::string crsf_frame(char type, const std::string &payload) {
  std::string f = "\xc8";
  f += static_cast<char>(payload.size() + 2), f += type, f += payload;
  uint8_t c = 0;
  for (size_t i = 2; i < f.size(); i++) {
    c ^= static_cast<uint8_t>(f[i]);
    for (int k = 0; k < 8; k++)
      c = static_cast<uint8_t>(c & 0x80 ? (c << 1) ^ 0xd5 : c << 1);
  }
  return f + static_cast<char>(c);
}
static std::string mode_frame(const std::string &mode) { return crsf_frame('\x21', mode + '\0'); }

// The battery: volts, amps, mAh used, percent; a flight controller that measures no current says 0 for both all the time
static void battery() {
  Air a(250);
  const auto say = [](Air &to, int dv, int da, int mah, int percent) {
    std::string f;
    for (const int v : {dv >> 8, dv, da >> 8, da, mah >> 16, mah >> 8, mah, percent})
      f += static_cast<char>(v & 255);
    f = crsf_frame('\x08', f);
    for (size_t at = 0, k = 1; at < f.size(); at += 5, k++)
      to.send(at + 5 >= f.size() ? 0 : static_cast<int>(k), f.substr(at, 5));
  };
  say(a, 154, 0, 0, 78);
  CHECK(a.link().battery && std::abs(a.link().volts - 15.4) < 0.01 && a.link().percent == 78 && !a.link().metered);
  say(a, 151, 1234, 70000, 70);
  CHECK(a.link().metered && std::abs(a.link().amps - 123.4) < 0.01 && a.link().mah == 70000);
  say(a, 151, 0, 0, 70); // (it stays one that measures)
  CHECK(a.link().metered && a.link().amps == 0);
  say(a, 140, 0, 0, 0); // (it has said a percentage: 0 is an empty battery)
  CHECK(a.link().gauged && a.link().percent == 0);
  Air b(250); // a sensor a little off, below 0; a percentage never known
  say(b, 154, -1, -1, 0);
  CHECK(b.link().battery && b.link().amps == 0 && b.link().mah == 0 && !b.link().metered && !b.link().gauged);
}

// The clock set back by an hour while a link is heard: its share of packets stays right, and it is lost when it goes, not an hour later
static void clock_back() {
  fpv::ElrsLinks links;
  double t = 10000;
  const auto run = [&](double seconds, bool heard) {
    for (const double end = t + seconds; t < end; t += 0.004) {
      studio::elrs::Packet p{};
      p.t = p.t_utc = t, p.rate_hz = 250, p.seed = 0x1234, p.type = kSticks, p.ota = 3;
      fpv::g_now = t;
      links.add(heard ? std::vector{p} : std::vector<studio::elrs::Packet>{}, t, 80);
    }
  };
  run(5, true);
  CHECK(links.list().at(0).seen >= 99);
  t -= 3600;
  run(1, true);
  CHECK(std::abs(links.list().at(0).seen - 50) <= 2); // (over 2 s, of which it has 1)
  run(3, true);
  CHECK(links.list().at(0).seen >= 99 && !links.list().at(0).lost);
  run(5, false);
  CHECK(links.list().at(0).lost && links.list().at(0).seen == 0);
  run(61, false);
  CHECK(links.list().empty());
}

// "Wide" switches: packets read as another link's before a sync packet names theirs. It then stands alone; a link that has named itself stays
static void named() {
  fpv::ElrsLinks links;
  double t = 1000;
  const auto send = [&](uint16_t seed, int type) {
    studio::elrs::Packet p;
    p.t = p.t_utc = t += 0.02, p.rate_hz = 50, p.seed = seed, p.type = type, p.ota = 3, p.bytes[0] = static_cast<uint8_t>(type);
    links.add({p}, t, 80);
  };
  const auto ids = [&] {
    std::string s;
    for (const fpv::ElrsLink &l : links.list())
      s += std::to_string(l.id) + " ";
    return s;
  };
  send(0x3638, kSticks), send(0x3438, kSticks), send(0x1234, kSticks);
  CHECK(ids() == "13880 13368 4660 ");
  send(0x3438, kSync);
  CHECK(ids() == "13368 4660 ");
  send(0x3538, kSync), send(0x3438, kSync);
  CHECK(ids() == "13368 4660 13624 ");
}

int main() {
  named();
  battery();
  clock_back();
  fpv::g_now = 1000;
  for (const int rate : {250, 333}) {
    const bool full = rate == 333;
    const size_t n = full ? 10 : 5;
    for (const std::string mode : {"OK", "STAB*", "a rather long one"}) {
      const std::string f = mode_frame(mode);
      Air a(rate);
      a.send(0, "", true), a.send(0, "", true);
      size_t at = 0;
      for (int k = 1; at < f.size(); k++) {
        const bool stats = full && k == 2; // (then only 6 bytes)
        const std::string chunk = f.substr(at, stats ? 6 : n);
        at += chunk.size();
        const int index = k > 1 && at >= f.size() ? 0 : k;
        a.send(index, chunk, stats);
        if (index)
          a.send(index, chunk, stats); // (not confirmed: once more)
        else
          break;
        if (k == 1 && at >= f.size())
          a.send(0, "", full); // (one of a single chunk: an empty one after it)
      }
      CHECK(a.link().mode == mode);
      CHECK(a.link().heard && a.link().dbm == -40 && a.link().lq == 99);
      a.rate = 150, a.send(0, "", true), a.send(0, "", true);
      CHECK(a.link().mode == mode && a.link().rate == rate); // (two could be wrong decodes)
      a.send(0, "", true);
      CHECK(a.link().mode.empty() && a.link().rate == 150);
    }
    if (full) { // a chunk sent again in another size, also as the last one: the receiver goes on from what it sent last
      const std::string f = mode_frame("a rather long one"); // (22 bytes)
      Air a(rate), b(rate), c(rate);
      a.send(1, f.substr(0, 6), true), a.send(1, f.substr(0, 10)), a.send(2, f.substr(10, 6), true), a.send(0, f.substr(16));
      b.send(1, f.substr(0, 10)), b.send(1, f.substr(0, 6), true), b.send(2, f.substr(6, 10)), b.send(0, f.substr(16));
      c.send(1, f.substr(0, 10)), c.send(2, f.substr(10, 6), true), c.send(2, f.substr(10, 10)), c.send(0, f.substr(20));
      CHECK(a.link().mode == "a rather long one" && b.link().mode == a.link().mode && c.link().mode == a.link().mode);
      Air d(rate);
      d.send(1, f.substr(0, 6), true), d.send(2, f.substr(6, 6), true), d.send(3, f.substr(12, 6), true), d.send(0, f.substr(12)); // (all of the rest fits)
      CHECK(d.link().mode == a.link().mode);
    }
    { // a chunk missed: nothing
      const std::string f = mode_frame("a rather long one that needs more");
      Air a(rate);
      a.send(1, f.substr(0, n)), a.send(3, f.substr(2 * n, n)), a.send(0, f.substr(3 * n, n));
      CHECK(a.link().mode.empty());
    }
  }
  return g_fail ? 1 : 0;
}
