// SPDX-License-Identifier: GPL-2.0-only
// A link's telemetry (src/elrs_links.h): the flight mode and the battery put together from their chunks, of 5 bytes, or at an 8-channel rate of
// 10 and of 6 beside the link statistics; nothing kept when the rate changes; and a clock
// that is set back.
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "../src/decode.h"
#include "../src/elrs_follow.h"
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

// Its receiver silent while the radio goes on, as with the quad's battery out: what it said is not shown as if it were of now, and after a battery swap
// nothing of the old one is. A pause as at the slowest telemetry (2.6 s), and the clock set back: nothing goes
static void silent() {
  Air a(250);
  const auto frame = [&](const std::string &f) {
    for (size_t at = 0, k = 1; at < f.size(); at += 5, k++)
      a.send(at + 5 >= f.size() ? 0 : static_cast<int>(k), f.substr(at, 5));
  };
  const auto volts = [&](int dv) { frame(crsf_frame('\x08', std::string{0, static_cast<char>(dv), 0, 50, 0, 1, 0, 60})); };
  const auto sticks = [&](double seconds) {
    for (const double end = a.t + seconds; a.t < end;) {
      studio::elrs::Packet p{};
      p.t = p.t_utc = a.t += 0.02, p.rate_hz = 250, p.seed = 0x1234, p.type = kSticks, p.ota = 3;
      fpv::g_now = a.t, a.links.add({p}, a.t, 80);
    }
  };
  fpv::g_now = a.t;
  volts(164), frame(mode_frame("ACRO")), a.send(0, "", true);
  for (int i = 0; i < 20; i++)
    sticks(2.6), a.send(0, "", true);
  CHECK(a.link().heard && a.link().battery && a.link().metered && a.link().mode == "ACRO" && !a.link().mode_old);
  sticks(14);
  CHECK(a.link().heard && a.link().battery);
  sticks(2);
  fpv::ElrsLink l = a.link();
  CHECK(!l.lost && l.seen > 0 && !l.heard && !l.battery && !l.gauged && !l.metered && l.mode_old);
  CHECK(l.mode == "ACRO"); // (the sticks stay off the menu of a quad that flew when it was last heard: stick_nav.h)
  a.send(0, "", true); // it answers again: nothing of before comes back with it
  l = a.link();
  CHECK(l.heard && l.lq == 99 && !l.battery && l.mode_old);
  volts(120), frame(mode_frame("OK"));
  l = a.link();
  CHECK(l.battery && std::abs(l.volts - 12) < 0.01 && std::abs(l.most_volts - 12) < 0.01 && l.mode == "OK" && !l.mode_old);
  a.t -= 3600, sticks(5);
  CHECK(a.link().heard && a.link().battery);
  sticks(12);
  CHECK(!a.link().heard && !a.link().battery);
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

// Where its receiver has its turn nothing comes from the radio: no loss, whether that answers or not
static void turns() {
  for (const bool answers : {false, true}) {
    fpv::ElrsLinks links;
    double t = 1000;
    for (int k = 0; k < 600; k++) {
      studio::elrs::Packet p;
      p.t = p.t_utc = t += 1 / 150.0, p.rate_hz = 150, p.seed = 0x1234, p.ota = 3, fpv::g_now = t;
      p.type = k % 2 ? studio::elrs::kTelemetry : k % 100 == 0 ? kSync : kSticks, p.bytes[0] = static_cast<uint8_t>(p.type);
      if (p.type == kSync)
        p.bytes[3] = 7 << 1; // (1:2)
      const bool comes = k % 2 ? answers : k < 400 || k % 4 == 0; // (at the end every second one is lost)
      links.add(comes ? std::vector{p} : std::vector<studio::elrs::Packet>{}, t, 80);
      if (k == 399)
        CHECK(links.list().at(0).ratio == 2 && links.list().at(0).seen >= 99);
    }
    CHECK(std::abs(links.list().at(0).seen - 66) <= 3); // (1.33 s of the 2 at a half)
  }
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
  send(0x2638, kSticks), send(0x2438, kSticks), send(0x1234, kSticks);
  CHECK(ids() == "9784 9272 4660 ");
  send(0x2438, kSync);
  CHECK(ids() == "9272 4660 ");
  send(0x2538, kSync), send(0x2438, kSync);
  CHECK(ids() == "9272 4660 9528 ");
  // The adapter begins anew and names it wrongly at first: still the one that is known, its channels handed on
  fpv::ElrsLinks again;
  int got = 0;
  again.channels_to = [&](const fpv::RcChannels &) { got++; };
  const auto packet = [&](uint16_t seed, int type) {
    studio::elrs::Packet p;
    p.t = p.t_utc = t += 0.02, p.rate_hz = 50, p.seed = seed, p.type = type, p.ota = 3, p.bytes[0] = static_cast<uint8_t>(type);
    again.add({p}, t, 80);
  };
  packet(0x2438, kSync), again.followed = 0x2438;
  for (int k = 0; k < 20; k++)
    packet(0x2438, kSticks);
  const int before = got;
  for (int k = 0; k < 20; k++)
    packet(0x2738, kSticks);
  CHECK(again.list().size() == 1 && again.list()[0].id == 0x2438 && again.list()[0].seen >= 40 && got >= before);
  packet(0x2738, kSync), packet(0x2738, kSticks); // (another radio after all: it says so itself)
  CHECK(again.list().size() == 2);
}

// The channels handed on, packet by packet: of the link picked, or without one of the one its adapter goes along with; all known, or none
static void channels() {
  constexpr uint16_t kMine = 0x1234, kOther = 0x0777;
  fpv::ElrsLinks links;
  std::vector<fpv::RcChannels> got;
  links.channels_to = [&](const fpv::RcChannels &c) { got.push_back(c); };
  double t = 1000;
  const auto packet = [&](uint16_t seed, int rate, int type) {
    studio::elrs::Packet p;
    p.t = p.t_utc = t += 1.0 / rate, p.rate_hz = rate, p.seed = seed, p.type = type, p.ota = 3, p.bytes[0] = static_cast<uint8_t>(type);
    return p;
  };
  // sticks at both ends, armed; the switch k (AUX2 on) at v, "hybrid"
  const auto hybrid = [&](uint16_t seed, int k, int v, bool arm = true) {
    studio::elrs::Packet p = packet(seed, 250, kSticks);
    p.bytes[1] = 0xff, p.bytes[2] = 0x03; // (roll 1023, pitch 0, throttle 0, yaw 0)
    p.bytes[6] = static_cast<uint8_t>(arm << 7 | k << 3 | v), set_crc(p.bytes, seed);
    return p;
  };
  const auto send = [&](const studio::elrs::Packet &p) { links.add({p}, t, 80); };
  for (int k = 0; k < 7; k++)
    send(hybrid(kMine, k, 0));
  CHECK(got.empty()); // (heard, but nobody picked it, and no adapter goes along with it)
  links.followed = kMine;
  send(hybrid(kMine, 0, 5));
  CHECK(got.size() == 1 && got[0].heard && got[0].ch[0] == 1811 && got[0].ch[1] == 172 && got[0].ch[2] == 172 && got[0].ch[4] == 1792 && got[0].ch[5] == 1792 && got[0].ch[6] == 191);
  for (int k = 0; k < 7; k++)
    send(hybrid(kOther, k, 0));
  CHECK(got.size() == 1);
  links.wanted = kOther; // (picked: it, though the adapter still goes along with the other one)
  send(hybrid(kMine, 1, 0)), send(hybrid(kOther, 1, 7, false));
  CHECK(got.size() == 1); // (one packet alone does not disarm: it is held until the next says the same)
  send(hybrid(kOther, 1, 7, false));
  CHECK(got.size() == 2 && got[1].ch[4] == 191 && got[1].ch[6] == 992);
  links.wanted = 0x0001; // (one that is not on the air: nobody else flies instead)
  send(hybrid(kMine, 1, 0)), send(hybrid(kOther, 1, 0));
  CHECK(got.size() == 2);
  links.wanted = -1;
  { // one that was found later than the next one: left out
    const studio::elrs::Packet late = hybrid(kMine, 0, 0), next = hybrid(kMine, 1, 0, false), then = hybrid(kMine, 1, 0, false);
    send(next), send(late), send(then);
    CHECK(got.size() == 3 && got[2].ch[4] == 191);
  }
  t += 3; // lost for a while: its switches may be elsewhere now
  for (int k = 0; k < 7; k++)
    CHECK((send(hybrid(kMine, k, 0)), got.size() == (k < 6 ? 3 : 4)));
  links.followed = -1; // (the slot reader has lost it for a moment)
  send(hybrid(kMine, 1, 0)), send(hybrid(kOther, 1, 0));
  CHECK(got.size() == 5);
  links.followed = kMine;
  // "wide": which switch, says the packet counter; without it the switches stay as they were, and are not guessed at first
  const auto sync = [&](uint16_t seed, int rate, int how) {
    studio::elrs::Packet p = packet(seed, rate, kSync);
    p.bytes[3] = static_cast<uint8_t>(how), send(p);
  };
  got.clear();
  t += 3;
  for (int n = 0; n < 16; n++) { // (nor taken before a sync packet said the telemetry ratio: they have a bit less with much of it)
    studio::elrs::Packet p = packet(kMine, 250, kSticks);
    p.bytes[6] = 127, set_crc(p.bytes, static_cast<uint16_t>(kMine ^ (n % 4 + 1) << 8)), p.nonce = n;
    send(p);
  }
  CHECK(got.empty());
  sync(kMine, 250, 0);
  for (int n = 0; n < 32; n++) {
    studio::elrs::Packet p = packet(kMine, 250, kSticks);
    p.bytes[6] = static_cast<uint8_t>(n < 24 ? 127 : 0x80), set_crc(p.bytes, static_cast<uint16_t>(kMine ^ (n % 4 + 1) << 8));
    p.nonce = n < 8 || n >= 24 ? -1 : n; // (the first that arms is held: one frame less)
    send(p);
  }
  CHECK(got.size() == 16 && got[8].ch[4] == 191 && got.back().ch[5] == 1792 && got.back().ch[11] == 1792 && got.back().ch[4] == 1792);
  // 13 bytes, 16 channels: the second set comes as kData; not before a sync packet said how many there are
  got.clear(), links.clear(), links.followed = kMine;
  const auto full = [&](bool second) {
    studio::elrs::Packet p = packet(kMine, 333, second ? kData : kSticks);
    p.full[0] = static_cast<uint8_t>(second ? 0x40 : 0), p.full[1] = second ? 0xff : 0, p.full[2] = second ? 0x03 : 0;
    from_full(p.full, p.bytes);
    return p;
  };
  for (int k = 0; k < 20; k++)
    send(full(k & 1));
  CHECK(got.empty());
  sync(kMine, 333, 1);
  for (int k = 0; k < 8; k++)
    send(full(k & 1));
  CHECK(got.size() == 5 && got.back().ch[8] == 2046 && got.back().ch[0] == 0);
  // ExpressLRS 4: how its switches are packed only a sync packet says; channel 5 is "armed", and channel 14 too; what could be its receiver's answer
  // (kData: an even packet counter) is nothing
  got.clear(), links.clear(), links.followed = kMine;
  const auto as4 = [](studio::elrs::Packet p, int nonce = -1) { return p.ota = 4, p.nonce = nonce, p; };
  const auto sync4 = [&](int rate, int how, int says = 0) { // (says: the rate it names, if another)
    studio::elrs::Packet p = as4(packet(kMine, rate, kSync));
    p.bytes[3] = static_cast<uint8_t>(number4(says ? says : rate)), p.bytes[4] = static_cast<uint8_t>(how), send(p);
  };
  for (int k = 0; k < 7; k++)
    send(as4(hybrid(kMine, k, 5)));
  sync4(250, 1, 500); // (about to go to 500 Hz: that one's switches, not these)
  send(as4(hybrid(kMine, 0, 5)));
  CHECK(got.empty());
  sync4(250, 1);
  for (int k = 0; k < 7; k++) {
    studio::elrs::Packet p = as4(hybrid(kMine, k, 5));
    send(p), p.type = kData, p.bytes[1] = 0, send(p);
  }
  CHECK(got.size() == 1 && got[0].ch[0] == 1811 && got[0].ch[4] == 1792 && got[0].ch[13] == 1792 && got[0].ch[5] == 1792 && links.list().at(0).sticks[0] == 1023);
  // ... "wide": which switch, by the packet counter, six bits each; the odd ones are enough for all of them
  sync4(250, 0);
  for (int n = 1; n < 32; n += 2) {
    studio::elrs::Packet p = as4(packet(kMine, 250, kSticks), n);
    p.bytes[6] = 0x80 | 63, send(p);
  }
  CHECK(got.size() == 10 && got.back().ch[5] == 1792 && got.back().ch[11] == 1792 && got.back().ch[13] == 1792);
  // ... 13 bytes: of a link with 8 channels, AUX1 with all its steps beside "armed"; with 16 or 12 none
  got.clear(), links.clear(), links.followed = kMine;
  const auto full4 = [&] {
    studio::elrs::Packet p = as4(packet(kMine, 333, kSticks));
    p.full[0] = 0x80, p.full[1] = p.full[6] = 0xff, p.full[2] = p.full[7] = 0x03;
    from_full(p.full, p.bytes), send(p);
  };
  sync4(333, 0);
  for (int k = 0; k < 8; k++)
    full4();
  CHECK(got.size() == 1 && got[0].ch[0] == 2046 && got[0].ch[4] == 2046 && got[0].ch[5] == 0 && got[0].ch[13] == 1792);
  for (const int how : {1, 0x80}) { // (16, and 12 as later versions say it)
    sync4(333, how), sync4(333, how), sync4(333, how);
    for (int k = 0; k < 30; k++)
      full4();
    CHECK(got.size() == 1 && links.list().at(0).sticks[0] == -1 && links.list().at(0).arm == -1); // (nor sticks in the list that would stand still)
  }
  // ... 12 as 4.0 and 4.1 have them: the sync packet says 8, and a second set comes. It counts with an odd counter (an even one could be an answer), the third
  // within a second of the one before; from then on nothing, until there was none for 11 s and then a sync packet comes (not by time alone: an armed radio may send
  // none, and its sets never change places then; nor by sync packets alone: they come three at a time after a change)
  const auto second4 = [&](int counter) {
    studio::elrs::Packet p = as4(packet(kMine, 333, kData));
    p.full[0] = 0x40;
    const uint16_t c = crc16(p.full, 11, static_cast<uint16_t>(kMine ^ counter));
    p.full[11] = static_cast<uint8_t>(c), p.full[12] = static_cast<uint8_t>(c >> 8);
    from_full(p.full, p.bytes), send(p);
  };
  sync4(333, 0), sync4(333, 0), sync4(333, 0);
  for (int k = 0; k < 8; k++)
    full4(), second4(2 * k);
  CHECK(got.size() == 2 && links.list().at(0).sticks[0] == 1023);
  second4(1), full4(), second4(3), full4();
  CHECK(got.size() == 4);
  second4(5), full4(), full4();
  CHECK(got.size() == 4 && links.list().at(0).sticks[0] == -1);
  sync4(333, 0), sync4(333, 0), sync4(333, 0), full4();
  CHECK(got.size() == 4);
  t += 30; // (lost: the 11 s begin when it is back)
  for (int k = 0; k < 30; k++)
    full4();
  CHECK(got.size() == 4 && links.list().at(0).arm == -1);
  sync4(333, 0);
  for (int k = 0; k < 8; k++)
    full4();
  CHECK(got.size() == 4 && links.list().at(0).sticks[0] == -1);
  for (int k = 0; k < 12; k++)
    t += 1, full4();
  CHECK(got.size() == 4);
  sync4(333, 0);
  for (int k = 0; k < 8; k++)
    full4();
  CHECK(got.size() == 5 && links.list().at(0).sticks[0] == 1023);
  for (int k = 0; k < 4; k++) // (damaged ones, now and then)
    t += 1.2, second4(1);
  full4();
  CHECK(got.size() == 6 && links.list().at(0).sticks[0] == 1023);
  // ... and one of its packets that the Scanner hands on without a version (its counter 0, the link's count lost): not taken, it could be an answer
  {
    studio::elrs::Packet p = hybrid(kMine, 0, 5, false);
    p.rate_hz = 333, send(p);
    CHECK(got.size() == 6 && links.list().at(0).arm == 1);
  }
  // One that turns the arm switch is held, and the link is lost: nothing of it counts when the link is back
  got.clear(), links.clear(), links.followed = kMine;
  send(hybrid(kMine, 3, 5)), t += 3;
  for (const int k : {0, 1, 2, 4, 5, 6})
    send(hybrid(kMine, k, 0));
  CHECK(got.empty());
  send(hybrid(kMine, 3, 0));
  CHECK(got.size() == 1 && got[0].ch[4] == 1792);
  // A binding phrase whose link was not heard yet: nobody else flies meanwhile
  got.clear(), links.clear(), links.wanted = fpv::ElrsLinks::kNobody, links.followed = kOther;
  for (int k = 0; k < 7; k++)
    send(hybrid(kOther, k, 0));
  CHECK(got.empty());
  links.wanted = kOther;
  send(hybrid(kOther, 0, 0));
  CHECK(got.size() == 1);
  links.wanted = -1;
  // Set to another rate: how many channels it had there says nothing, until its next sync packet
  got.clear(), links.clear(), links.followed = kMine;
  sync(kMine, 250, 1);
  for (int k = 0; k < 7; k++)
    send(hybrid(kMine, k, 0));
  CHECK(got.size() == 1);
  for (int k = 0; k < 20; k++)
    send(full(k & 1));
  CHECK(got.size() == 1);
  sync(kMine, 333, 0);
  for (int k = 0; k < 8; k++)
    send(full(k & 1));
  CHECK(got.size() == 6 && got.back().ch[0] == 2046 && got.back().ch[8] != 2046); // (12 channels: the second set has the sticks too)
}

int main() {
  named();
  channels();
  battery();
  silent();
  clock_back();
  turns();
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
