// SPDX-License-Identifier: GPL-2.0-only
// Offline: made ExpressLRS transmitters of 3 and of 4 over the whole band, and a receiver as the AIC8800D80 is: 20 MHz of it, 4 bits, and up to 1.9 ms lost at each tune.
// One link at each rate; of 4 also with a receiver that answers at the radio's own time (nothing but the packet counter tells its answers from sticks then),
// two links at once, a radio begun anew, a link lost and back, and a weak one. And with the binding phrase typed in, which says the hop order.
#include <algorithm>
#include <cstdio>
#include <future>
#include <mutex>
#include <random>
#include <time.h>

#include "../src/elrs_hopper.h"
#include "elrs_burst.h"

using namespace studio::elrs;
using fpv::ElrsHopper;
using cf = std::complex<float>;

namespace studio {
std::mutex &fftw_plan_mutex() { // (in fpvnow: src/elrs_links.cpp)
  static std::mutex m;
  return m;
}
} // namespace studio

constexpr double fs = ElrsHopper::kFs;

// A made transmitter, and its receiver's slots
struct Tx {
  const Mode &m;
  int v; // ExpressLRS 3 or 4
  Uid uid;
  std::array<uint8_t, kHopLength> seq;
  uint16_t seed16;
  bool mirrored;
  double period, base = 1000;                         // samples: a slot; its first one
  long shift = 0;                                     // its packet counter and its place in the hop order are so much ahead of its slots
  double from = 0, to = 1e18, off = 1e18, on = 1e18;  // it sends in [from, to), but not in [off, on)
  double quiet = 1e18;                                // from here on it sends no sync packets
  int ratio = 8;                                      // every so many-th slot is its receiver's ...
  bool answers = false;                               // ... which answers there, at the radio's own time and carrier (as heard next to the quad)
  long slot = -1;
  int chan = 0;
  double start = 0;
  std::vector<cf> burst;
  std::vector<int> sticks; // by slot: its first stick; -1: a sync packet, -2: the receiver's
  Tx(int rate, int version, const char *phrase, double ppm) : m(*mode_for(rate)), v(version), uid(uid_of_phrase(phrase)), seq(hop_sequence(uid, version)),
    seed16(static_cast<uint16_t>((uid[4] << 8 | uid[5]) ^ (version == 4 ? 4 << 8 : 3))), mirrored(!(uid[5] & 1)), period(m.slot_us * 1e-6 * fs * (1 + ppm * 1e-6)) {}
  int seed() const { return seed16 & 0x3FFF; }
  void next(uint64_t now, int mhz, std::mt19937 &rng) { // its slot that begins by now
    while (static_cast<double>(now) >= base + static_cast<double>(slot + 1) * period) {
      slot++;
      const long id = slot + shift;
      const int nonce = static_cast<int>(id & 255), index = static_cast<int>(id / m.hop_every % kHopLength);
      chan = seq[static_cast<size_t>(index)], start = base + static_cast<double>(slot) * period;
      uint8_t b[kFullBytes] = {0};
      const bool full = m.bytes == kFullBytes, answer = nonce % ratio == 0;
      int stick = -1;
      if (chan == (v == 4 ? kSyncChannel4 : kSyncChannel) && id % m.hop_every == m.hop_every - 1 && start < quiet) {
        const uint8_t how = static_cast<uint8_t>((ratio == 2 ? 7 : 5) << 1 | 1);
        const uint8_t s[kBytes] = {kSync, static_cast<uint8_t>(index), static_cast<uint8_t>(nonce), v == 4 ? static_cast<uint8_t>(number4(m.rate_hz)) : how, v == 4 ? how : uid[3], uid[4], uid[5], 0};
        std::copy(s, s + kBytes, b);
      } else {
        stick = static_cast<int>(rng() % 1024);
        const uint64_t w = static_cast<uint64_t>(answer ? 1023 - stick : stick) | 512ull << 10 | 100ull << 20 | 900ull << 30; // (an answer of 4 looks like sticks: others)
        for (int j = 0; j < 5; j++) b[1 + j] = static_cast<uint8_t>(w >> (8 * j));
      }
      const int counter = v == 4 && b[0] != kSync ? nonce : 0; // (ExpressLRS 4: in the CRC)
      if (full) {
        const uint16_t c = crc16(b, 11, static_cast<uint16_t>(seed16 ^ counter));
        b[11] = static_cast<uint8_t>(c), b[12] = static_cast<uint8_t>(c >> 8);
      } else set_crc(b, static_cast<uint16_t>((seed16 & 0x3FFF) ^ counter));
      sticks.push_back(answer ? -2 : stick);
      burst.clear();
      // (made only where it is heard: where the receiver is now, or for the block after a tune)
      const double f = (channel_mhz(chan) - mhz) * 1e6 - 20e3;
      if ((!answer || answers) && start >= from && start < to && !(start >= off && start < on) && std::abs(f) < 9.9e6) {
        std::vector<int> syms;
        symbols_from_bytes(b, m, syms);
        burst = elrs_burst(m, syms, fs, (mirrored ? -1 : 1) * f, 0, 1, 0);
        if (mirrored) for (auto &x : burst) x = std::conj(x);
      }
    }
  }
  cf at(uint64_t now) const {
    const double k = static_cast<double>(now) - start;
    return k >= 0 && k < static_cast<double>(burst.size()) ? burst[static_cast<size_t>(k)] : cf(0);
  }
};

enum class What { One, Typed, Answers, Two, Anew, Back, Armed, Weak, Faint };

// version: the link's; what: see main; scans: ElrsHopper::scans, once it follows
static bool follow(int rate, double ppm, const char *phrase, double wobble, bool scans, int version = 3, What what = What::One, int other = 0) {
  const double secs = what == What::Weak ? 12 : what == What::Faint ? 21 : what == What::Armed ? 41 : what >= What::Two ? 20 : rate <= 100 ? 14 : 8;
  std::mt19937 rng(static_cast<unsigned>(rate));
  std::normal_distribution<float> g(0, 0.25f);
  std::uniform_real_distribution<double> u(0, 1);
  std::vector<cf> hiss(1 << 20);
  std::vector<int8_t> x(2 * 30976);
  for (auto &v : hiss) v = {g(rng), g(rng)};
  std::vector<Tx> tx;
  tx.emplace_back(rate, version, phrase, ppm);
  size_t watched = 0;  // the one that is followed, and counted ...
  double mark = 0;     // ... from this sample on
  const char *name = version == 4 ? ", ExpressLRS 4" : "";
  ElrsHopper h;
  if (what == What::Typed) { // its binding phrase is typed in: ElrsSlots::yours
    uint64_t uid = 0;
    for (const uint8_t b : tx[0].uid)
      uid = uid << 8 | b;
    h.yours(uid), name = version == 4 ? ", ExpressLRS 4, its phrase typed in" : ", its phrase typed in";
  } else if (what == What::Answers) {
    tx[0].answers = true, tx[0].ratio = rate == 500 ? 2 : 8, name = rate == 500 ? ", ExpressLRS 4, its receiver answers in every 2nd slot" : ", ExpressLRS 4, its receiver answers in every 8th slot";
  } else if (what == What::Two) { // another radio beside it, of 3 or of 4, at its own rate
    tx.emplace_back(other == 4 ? rate : 250, other, "a third one", -ppm), tx[1].base = 5000.3, tx[1].shift = 1234, tx[1].answers = other == 4;
    name = version == 3 ? ", beside one of ExpressLRS 4" : other == 4 ? ", ExpressLRS 4 beside another of 4" : ", ExpressLRS 4 beside one of 3";
  } else if (what == What::Anew) { // off for 2 s, then begun anew: another place in its hop order, another time
    tx[0].to = 6 * fs, tx.emplace_back(rate, version, phrase, ppm), tx[1].from = mark = 8 * fs, tx[1].base = 1000 + 0.37 * tx[1].period, tx[1].shift = 12345;
    watched = 1, name = ", ExpressLRS 4, begun anew after 8 s";
  } else if (what == What::Back) { // not heard for 3 s, its clock goes on
    tx[0].off = 6 * fs, tx[0].on = mark = 9 * fs, name = ", ExpressLRS 4, lost for 3 s and back after 9 s";
  }
  if (what == What::Armed) { // armed with its telemetry at "Disarmed": no sync packets from 5 s on; then not heard for 3 s. (Real ones were 4 to 16 ppm apart: there it takes 3 minutes and more)
    tx[0].quiet = 5 * fs, tx[0].off = 33 * fs, tx[0].on = mark = 36 * fs, name = ", ExpressLRS 4, no sync packets after 5 s, lost for 3 s and back after 36 s";
  }
  float loud = what == What::Weak ? 0.34f : 1; // (14 dB over a channel's noise, 8 in the fold, where the Scanner finds neither 3 nor 4)
  if (what == What::Weak)
    name = version == 4 ? ", ExpressLRS 4, weak" : ", weak";
  if (what == What::Faint) // (from 8 s on 7 dB over a channel's noise: no burst stands out then, the Scanner has it only by its clock)
    tx[0].off = 14 * fs, tx[0].on = mark = 17 * fs, name = version == 4 ? ", ExpressLRS 4, faint from 8 s on, lost for 3 s and back after 17 s" : ", faint from 8 s on, lost for 3 s and back after 17 s";
  double slip = 0; // the chip's sample numbers fall behind at each tune: it counts the hole in 256s, cut off twice, and not its recorder's start (MEASURED: 4 to 6 us each, by a new start; in place, as fpvNOW tunes it now, none that adds up: 100 s at 500 Hz lie within 0.15 ms of a line)
  uint64_t said = 0;
  std::vector<Packet> pk;
  long wrong = 0, read = 0, at0 = -1, last = -1, longest = 0, tunes = 0, others = 0;
  double work = 0, beside = -1, apart = 0; // (s) the other one's last packet, and the longest time without one while this one is followed
  int mhz = ElrsHopper::kHome;
  std::vector<std::pair<uint64_t, int>> told; // (when it hears there, where)
  for (uint64_t t = 0; static_cast<double>(t) < secs * fs;) {
    // A tune: the packet begun is lost, and then some. The stream goes on with a block of its own
    size_t n = x.size() / 2;
    if (what == What::Faint && static_cast<double>(t) > 8 * fs)
      loud = 0.15f;
    if (!told.empty() && told[0].first < t + n + static_cast<uint64_t>(1.3e-3 * fs)) // (so long it hears nothing: MEASURED, the middle one. Packets are cut off by it: none may come out wrong)
      mhz = told[0].second, t = std::max(t, told[0].first), told.erase(told.begin()), slip += what == What::Armed || (what == What::Faint && !scans) ? 0 : ((u(rng) + u(rng)) * 12.8e-6 - 6.5e-6) * fs;
    for (size_t i = 0; i < n; i++) {
      const uint64_t now = t + i;
      cf v = hiss[(now + now / hiss.size() * 7919) % hiss.size()];
      for (Tx &one : tx)
        one.next(now, mhz, rng), v += loud * one.at(now);
      const auto four = [](float a) { return static_cast<int8_t>(std::clamp(std::floor(a * 4), -8.f, 7.f) * 16 + 8); };
      x[2 * i] = four(v.real()), x[2 * i + 1] = four(v.imag());
    }
    t += n;
    timespec a, b;
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &a);
    said = static_cast<uint64_t>(static_cast<double>(t) - slip);
    h.scans = scans;
    const Tx &w = tx[watched];
    h.feed(x.data(), n, said - n, static_cast<double>(t) / fs, pk, tx.size() > 1 ? w.seed() : -1);
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &b);
    work += static_cast<double>(b.tv_sec - a.tv_sec) + 1e-9 * static_cast<double>(b.tv_nsec - a.tv_nsec);
    if (const double now = static_cast<double>(t) / fs; what == What::Two && h.slots().follows() >= 0) { // (beside the one that is followed the other one is still heard)
      if (beside < 0 || std::any_of(pk.begin(), pk.end(), [&](const Packet &p) { return p.seed == tx[1].seed(); }))
        beside = now;
      apart = std::max(apart, now - beside);
    }
    for (const Packet &p : pk) {
      if (p.nonce < 0 || h.slots().follows() < 0 || static_cast<double>(t) < mark) continue;
      if (p.seed != w.seed()) {
        others++; // (the slot reader's are its link's alone)
        continue;
      }
      const long k = w.slot - static_cast<uint8_t>(w.slot + w.shift - p.nonce); // (which one it was: the nearest to the newest)
      if (k < 0 || k <= last || p.type == kTelemetry) continue;
      if (at0 < 0) at0 = k, last = k;
      read++, longest = std::max(longest, k - last - 1), last = k;
      int c[4];
      sticks_of(w.m.bytes == kFullBytes ? p.full : p.bytes, c);
      if (p.type == kSticks) wrong += w.sticks[static_cast<size_t>(k)] != c[0] || (w.v == 4 && p.nonce % 2 == 0);
    }
    for (ElrsHopper::Tune to; h.tune(to);) {
      const double by = to.by ? static_cast<double>(to.by) + slip + (u(rng) - 0.5) * 2 * wobble * fs : static_cast<double>(t) + 3e-3 * fs;
      told.push_back({static_cast<uint64_t>(by), to.mhz}), tunes++;
    }
  }
  const Tx &w = tx[watched];
  const auto c = h.slots().counts();
  const long due = at0 < 0 ? 0 : std::count_if(w.sticks.begin() + at0, w.sticks.end(), [](int s) { return s != -2; });
  const double from = (static_cast<double>(at0) * w.period + w.base - 1000 - mark) / fs;
  const double share = due ? 100.0 * static_cast<double>(read) / static_cast<double>(due) : 0, least = what == What::Faint ? 30 : what == What::Two ? 55 : w.ratio == 2 ? 60 : rate <= 100 ? 97 : rate <= 150 ? 91 : 75; // (a tune costs a packet: with every 2nd slot the receiver's, one of the radio's two a hop)
  const bool ok = h.slots().follows() == w.seed() && !wrong && !others && share > least && at0 >= 0 && from < (what == What::Faint ? 2 : version == 4 && rate <= 100 ? 9 : 6) && apart < 4;
  std::printf("%s %3d Hz %+.0f ppm, tunes out by %.1f ms%s%s: reads from %.2f s on, %ld of %ld (%.1f %%; its own count %llu of %llu), at most %ld in a row missed, %ld tunes, %ld wrong; %.1f %% of a core\n", ok ? "ok  " : "FAIL", rate, ppm, 1e3 * wobble, scans ? "" : ", no search", name,
              from, read, due, share, static_cast<unsigned long long>(c.read), static_cast<unsigned long long>(c.slots), longest, tunes, wrong, 100 * work / secs);
  if (what == What::Two)
    std::printf("     the other one: at most %.2f s without a packet\n", apart);
  return ok;
}

int main() {
  std::vector<std::future<bool>> all;
  const auto go = [&](int rate, bool scans, int version, What what = What::One, int other = 0) {
    all.push_back(std::async(std::launch::async, follow, rate, rate % 100 ? 12.0 : -12.0, rate % 100 ? "test phrase" : "another phrase", scans ? 0.0 : 0.3e-3, scans, version, what, other));
  };
  for (const int rate : {50, 100, 150, 250, 333, 500})
    for (const bool scans : {true, false})
      go(rate, scans, 3);
  for (const int rate : {50, 100, 150, 250, 333, 500})
    go(rate, rate % 100 != 0, 4);
  for (const int version : {3, 4})
    for (const int rate : {50, 150, 500})
      go(rate, true, version, What::Typed);
  go(500, true, 4, What::Answers), go(250, false, 4, What::Answers), go(50, true, 4, What::Answers);
  go(500, true, 4, What::Two, 3), go(250, true, 4, What::Two, 4), go(150, true, 3, What::Two, 4);
  all.push_back(std::async(std::launch::async, follow, 500, 100.0, "test phrase", 0.3e-3, false, 4, What::Armed, 0));
  for (const int version : {3, 4})
    all.push_back(std::async(std::launch::async, follow, 250, 12.0, "test phrase", 0.3e-3, true, version, What::Weak, 0));
  all.push_back(std::async(std::launch::async, follow, 250, 12.0, "test phrase", 0.3e-3, true, 4, What::Faint, 0));
  all.push_back(std::async(std::launch::async, follow, 500, 12.0, "test phrase", 0.3e-3, true, 3, What::Faint, 0));
  for (const int version : {3, 4}) // (and picked: the Scanner hardly hears it while it is followed. Without the slip, which it could not follow then)
    all.push_back(std::async(std::launch::async, follow, 250, 12.0, "test phrase", 0.3e-3, false, version, What::Faint, 0));
  go(250, true, 4, What::Anew), go(500, true, 4, What::Back), go(50, true, 4, What::Back);
  bool ok = true;
  for (auto &a : all) ok &= a.get();
  return !ok;
}
