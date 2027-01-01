// SPDX-License-Identifier: GPL-2.0-only
// A made link that hops over the whole band, folded into 5 MS/s, heard by elrs::Scanner and ElrsSlots as an Adapter has them: how many of its
// packets are read at each rate, plain and mirrored, under noise, under a strong emitter, over a hole and over a retune. Of ExpressLRS 3, and of 4:
// there a packet that comes out as sticks with an even packet counter, as its receiver's answers have it, counts as wrong.
// With the binding phrase typed in (ElrsSlots::yours) a link is to be known from its first sync packet on.
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <bit>
#include <map>
#include <set>
#include <mutex>
#include <set>
#include <thread>

#include "../src/elrs_slots.h"
#include "elrs_burst.h"

namespace studio {
std::mutex &fftw_plan_mutex() {
  static std::mutex m;
  return m;
}
} // namespace studio
using namespace studio::elrs;
using cf = std::complex<float>;

struct Case {
  const char *name;
  int rate;
  const char *phrase;
  double seconds = 4;
  float noise = 0.1F;     // of 5 MHz, a component; a packet's level is 1
  float later = 0;        // ... from the middle on
  bool emitter = false;   // 20 dB over the link, 1.6 of 9.8 ms, in both antennas with one direction
  bool often = false;     // ... 0.4 of 2.5 ms: in every packet
  bool hole = false;      // 60 ms lost in the middle
  bool holes = false;     // from the middle on 0.1 ms lost just before most packets, where the noise is measured (80 MS/s)
  bool retune = false;    // away for a second in the middle, the clock of the samples anew
  bool wide = false;      // "wide" switches
  int ratio = 64;         // from the middle on the receiver answers in every so many-th slot (before: every 64th)
  double after = 0;       // s: as a real radio (MEASURED: 55 us): the packet after a slot in which it heard no answer so much later, its sync packets 9 us
                          // earlier, and all of them now and then 9 us later; `ratio` from the start
  float silent = 0;       // ... the share of its slots its receiver leaves empty; in the first half:
  float silent_first = 1;
  int first_ratio = 0;    // ... another ratio in the first half
  double jump = 0;        // from the middle on all of its packets so many slots later
  double beside = 0;      // from the middle on so many packets a second of another link, as the Scanner gives them (0.4: its sync packets)
  const char *other = nullptr; // from the middle on another transmitter instead, with this phrase
  float louder = 1;       // ... and the link is so much louder
  bool whole = false;     // 80 MS/s, one antenna, not folded; with both: 20 MS/s, two antennas, folded four times
  bool both = false;
  float answer = 1;       // its receiver's level
  double answers_least = 0.9;
  double least = 0.97;    // of the packets from the time on when it is known
  int ota = 3;            // ExpressLRS 3 or 4
  int other_ota = 0;      // ... of `other` (0: the same)
  bool alike = false;     // its receiver answers at the radio's own time and carrier: nothing but the packet counter tells them apart (ExpressLRS 4)
  const char *typed = nullptr; // the binding phrase typed in (ElrsSlots::yours): the link's own, or another's
  int strays = 0;         // so many packets may come out with another's packet counter
  double astray = 0;      // this share of the Scanner's packets is said to be on a channel 7 MHz away
  double by = 0;          // s: known by then at the latest
  int says = 0;           // ExpressLRS 4: its sync packets name this rate, as before it goes there: not to be followed
  // out
  int found = 0; // answers the Scanner saw by itself
  int asked = 0, answers = 0;
  int sent = 0, read = 0, wrong = 0, twice = 0, alone = 0, miscounted = 0;
  double from = 0, back = 0, db = 0;
  double slots = 0;       // the share of the slots read by the slot reader itself in the second half
  float db_first = 0, db_last = 0; // the last packet's of each half
};

constexpr uint16_t kBeside = 0x1234;

static void run(Case &c) {
  const double fs = c.both ? 20e6 : c.whole ? 80e6 : fpv::kFoldFs, centre = c.whole ? 2442e6 : fpv::ElrsSlots::kCentre;
  const Mode &m = *mode_for(c.rate);
  Uid uid = uid_of_phrase(c.phrase);
  int v = c.ota;
  const auto seed_of_uid = [&] { return static_cast<uint16_t>((uid[4] << 8 | uid[5]) ^ (v == 4 ? 4 << 8 : 3)); };
  uint16_t seed16 = seed_of_uid(), seed = seed16 & 0x3FFF, before = seed;
  bool mirrored = !(uid[5] & 1), changed = false;
  auto order = hop_sequence(uid, v);
  std::mt19937 rng(7);
  std::normal_distribution<float> g(0, c.noise);
  std::uniform_real_distribution<float> wobble(0, 1);
  const double T = m.slot_us * 1e-6 * (1 + 15e-6), begin = 0.0123, cfo = 23e3;
  constexpr int kRatio = 64;
  Scanner sc;
  fpv::ElrsSlots sl;
  sc.reset(c.whole ? fpv::ElrsSlots::scan_fs(fs) : fs, centre), sl.reset(fs, centre);
  uint64_t typed = 0;
  for (const uint8_t b : uid_of_phrase(c.typed ? c.typed : ""))
    typed = typed << 8 | b;
  sl.yours(c.typed ? typed : 0);
  std::map<long, std::array<uint8_t, kFullBytes>> truth;
  const size_t n = c.whole && !c.both && !c.holes ? 65536 : 8192;
  std::vector<cf> late_a(n * (c.holes ? 40 : 16)), late_b(late_a.size()); // (what bursts put beyond the bank in hand)
  std::map<long, int> got;
  std::set<long> asked;
  long next = 0;
  double away = 0;
  bool was = false, silent = false;
  double odd = 0;
  long jumps = -1; // the first slot after the jump
  fpv::ElrsSlots::Counts half{};
  std::vector<cf> a(n), b(n);
  std::vector<Packet> pk;
  double due = c.seconds / 2; // (the other link's next packet)
  const auto besides = [&](double t_end_) {
    for (; c.beside > 0 && due < t_end_; due += 1 / c.beside) {
      Packet p{};
      p.t = due, p.seed = kBeside, p.rate_hz = c.rate, p.type = c.beside < 1 ? kSync : kSticks, p.mhz = 2440.4, p.db = 30;
      pk.push_back(p);
    }
  };
  int sum = 0;
  double synced = 0; // its last sync packet
  for (uint64_t at = 0;; at += n) {
    const double t = static_cast<double>(at) / fs, e = t + static_cast<double>(n) / fs;
    if (t > c.seconds)
      break;
    if (c.other && !changed && t > c.seconds / 2)
      changed = true, uid = uid_of_phrase(c.other), v = c.other_ota ? c.other_ota : v, seed16 = seed_of_uid(), seed = seed16 & 0x3FFF, mirrored = !(uid[5] & 1), order = hop_sequence(uid, v);
    if (jumps < 0 && t > c.seconds / 2)
      jumps = next;
    for (; begin + (static_cast<double>(next) + std::min(c.jump, 0.)) * T < e; next++) { // its packets that begin in this bank
      const int hop = static_cast<int>(next / m.hop_every), ch = order[static_cast<size_t>(hop % kHopLength)], in = static_cast<int>(next % m.hop_every);
      const bool later = t > c.seconds / 2;
      const int ratio = later || c.after > 0 ? (later || !c.first_ratio ? c.ratio : c.first_ratio) : kRatio;
      const bool answers = next % ratio == 0 && next; // (its receiver's: 60 us late, on a carrier of its own)
      if (const bool none = silent; silent = answers && c.after > 0 && wobble(rng) < (later ? c.silent : c.silent_first), silent)
        continue;
      else if (c.after > 0)
        odd = (none ? c.after : 0) + (wobble(rng) < 0.35F ? 9e-6 : 0) + 2e-6 * static_cast<double>(wobble(rng));
      uint8_t p[kFullBytes] = {0};
      if (answers) { // (ExpressLRS 4: link statistics and data by turns, with the types of sticks and of data)
        p[0] = v == 4 ? static_cast<uint8_t>(next / ratio % 2) : kTelemetry | (m.bytes == kFullBytes ? 4 : 0);
        for (int i = 1; i < (m.bytes == kFullBytes ? 11 : 7); i++)
          p[i] = static_cast<uint8_t>(next * 13 + i);
      } else if (hop % 40 == 0 && in == 1 + (ratio == 2 && next % 2 == 0)) {
        const uint8_t how = static_cast<uint8_t>((8 - std::countr_zero(static_cast<unsigned>(ratio))) << 1 | 1);
        const uint8_t y[7] = {kSync, static_cast<uint8_t>(hop % kHopLength), static_cast<uint8_t>(next), v == 4 ? static_cast<uint8_t>(number4(c.says ? c.says : c.rate)) : how, v == 4 ? how : uid[3], uid[4], uid[5]};
        std::copy(y, y + 7, p), synced = begin + static_cast<double>(next) * T;
        odd -= c.after > 0 ? 9e-6 : 0;
      } else {
        p[0] = kSticks;
        for (int i = 1; i < (m.bytes == kFullBytes ? 11 : 7); i++)
          p[i] = static_cast<uint8_t>(next * 37 + i * 11);
      }
      const int counter = v == 4 && (p[0] & 3) != kSync ? static_cast<int>(next & 255) : 0; // (ExpressLRS 4: in the CRC)
      if (m.bytes == kFullBytes) {
        const uint16_t q = crc16(p, 11, static_cast<uint16_t>(seed16 ^ counter));
        p[11] = static_cast<uint8_t>(q), p[12] = static_cast<uint8_t>(q >> 8);
      } else {
        set_crc(p, static_cast<uint16_t>((c.wide && p[0] == kSticks ? seed ^ (in + 1) << 8 : seed) ^ counter));
      }
      std::copy(p, p + kFullBytes, truth[next].begin());
      if (answers)
        asked.insert(next);
      std::vector<int> sy;
      symbols_from_bytes(p, m, sy);
      const bool apart = answers && !c.alike;
      const double f = channel_mhz(ch) * 1e6 - centre + (apart ? -31e3 : cfo); // (folds by itself)
      // (the burst's own time falls between two samples: its samples are taken there)
      const double when = begin + static_cast<double>(next) * T - t + (apart ? 60e-6 : odd) + (later ? c.jump * T : 0), whole = std::floor(when * fs) / fs;
      std::vector<cf> x = elrs_burst(m, sy, fs, mirrored ? -f : f, 0, 1, when - whole + 1e-9);
      const size_t o = static_cast<size_t>(std::lround(whole * fs));
      for (size_t i = 0; i < x.size() && o + i < late_a.size(); i++) {
        const cf v = (answers ? c.answer : 1) * (later ? c.louder : 1) * (mirrored ? std::conj(x[i]) : x[i]);
        late_a[o + i] += v, late_b[o + i] += v * cf(0.2F, 0.7F);
      }
    }
    if (t <= c.seconds / 2)
      half = sl.counts();
    const float up = c.later > 0 && t > c.seconds / 2 ? c.later / c.noise : 1;
    for (size_t i = 0; i < n; i++)
      a[i] = late_a[i] + up * cf(g(rng), g(rng)), b[i] = late_b[i] + up * cf(g(rng), g(rng));
    std::copy(late_a.begin() + static_cast<long>(n), late_a.end(), late_a.begin()), std::copy(late_b.begin() + static_cast<long>(n), late_b.end(), late_b.begin());
    std::fill(late_a.end() - static_cast<long>(n), late_a.end(), cf(0)), std::fill(late_b.end() - static_cast<long>(n), late_b.end(), cf(0));
    if (c.emitter && at / (static_cast<uint64_t>(std::lround(fs / 5e6)) * 8192 / (c.often ? 4 : 1)) % 6 == 5) {
      std::normal_distribution<float> loud(0, 7);
      for (size_t i = 1000; i < n; i++) {
        const cf v(loud(rng), loud(rng));
        a[i] += v, b[i] += v * cf(-0.6F, 0.5F);
      }
    }
    if (c.hole && t > c.seconds / 2 && t < c.seconds / 2 + 0.06) {
      sc.gap(n), sl.gap(n);
      continue;
    }
    if (const double x = begin + std::round((e - 30e-6 - begin) / T) * T; c.holes && t > c.seconds / 2 && t < x - 40e-6 && e > x - 10e-6) {
      sc.gap(n / static_cast<size_t>(fs / fpv::ElrsSlots::scan_fs(fs))), sl.gap(n);
      continue;
    }
    if (c.retune && t > c.seconds / 2 && t < c.seconds / 2 + 1) {
      away = e;
      continue;
    }
    if (c.retune && away > 0 && away == t)
      sc.reset(c.whole ? fpv::ElrsSlots::scan_fs(fs) : fs, centre), sl.reset(fs, centre);
    pk.clear();
    const bool along = sl.follows() >= 0; // (the packet it begins with has no counter yet)
    const double utc = 1000 + e + (away > 0 ? 0.4e-3 : 0); // (a new run's stamps are not quite the old one's)
    if (c.whole) { // (as Adapter::elrs_bank)
      const size_t each = static_cast<size_t>(fs / fpv::ElrsSlots::scan_fs(fs));
      std::vector<cf> few(n / each), few_b(n / each);
      std::vector<uint64_t> w(n);
      const auto s12 = [](float v) { return static_cast<uint64_t>(std::clamp(static_cast<int>(std::lround(60 * v)), -2048, 2047) & 0xfff); };
      for (size_t i = 0; i < n; i++)
        w[i] = s12(a[i].real()) | s12(a[i].imag()) << 12 | (c.both ? s12(b[i].real()) << 24 | s12(b[i].imag()) << 36 : 0);
      for (size_t i = 0; i < few.size(); i++)
        few[i] = a[each * i] * 60.F, few_b[i] = b[each * i] * 60.F;
      sc.feed(few.data(), few.size(), e - away, utc, pk, c.both ? few_b.data() : nullptr);
      c.found += static_cast<int>(std::count_if(pk.begin(), pk.end(), [](const Packet &p) { return p.type == kTelemetry; }));
      for (Packet &p : pk)
        if (c.astray > 0 && wobble(rng) < c.astray)
          p.mhz += p.mhz > 2440 ? -7 : 7;
      besides(e);
      sl.feed(w.data(), c.both, n, e - away, utc, pk, -1);
    } else {
      sc.feed(a.data(), n, e - away, utc, pk, b.data());
      c.found += static_cast<int>(std::count_if(pk.begin(), pk.end(), [](const Packet &p) { return p.type == kTelemetry; }));
      for (Packet &p : pk)
        if (c.astray > 0 && wobble(rng) < c.astray)
          p.mhz += p.mhz > 2440 ? -7 : 7;
      besides(e);
      sl.feed(a.data(), b.data(), n, e - away, utc, pk, -1);
    }
    if (double &first = away > 0 ? c.back : c.from; !was && sl.follows() >= 0 && first == 0) // (what is lost later counts)
      first = e - away;
    was = sl.follows() >= 0;
    if (changed && c.back == 0 && sl.follows() == seed)
      c.back = e - c.seconds / 2;
    for (const Packet &p : pk) {
      if (p.seed == kBeside)
        continue;
      double x = (p.t + away - begin) / T;
      if (jumps >= 0 && std::lround(x - c.jump) >= jumps)
        x -= c.jump;
      const long k = std::lround(x);
      const auto it = truth.find(k);
      if (std::abs(x - static_cast<double>(k)) * T > 0.1e-3 || it == truth.end() || (p.seed != seed && p.seed != before) || p.rate_hz != c.rate || std::memcmp(it->second.data(), m.bytes == kFullBytes ? p.full : p.bytes, static_cast<size_t>(m.bytes)))
        c.wrong++;
      else if (p.type == kSticks && (asked.count(k) || (p.ota == 4 && k % 2 == 0))) // (an answer as sticks, or what could be one)
        c.wrong++;
      else if (got[k]++)
        c.twice++;
      // (after a retune the counter is the computer's clock's until a sync packet says it: no packet has one before)
      if (c.wrong == 0 && (p.nonce >= 0 ? p.nonce != (k & 255) : along && sl.follows() >= 0 && t > c.seconds - 1 && (away == 0 || (synced > away + 0.05 && e > synced + 0.02))))
        c.miscounted++;
      c.miscounted += c.ota == 3 && away > 0 && synced < away && p.nonce >= 0;
      (t < c.seconds / 2 ? c.db_first : c.db_last) = p.type == kTelemetry ? (t < c.seconds / 2 ? c.db_first : c.db_last) : p.db;
      c.alone += sl.follows() < 0, c.db += static_cast<double>(p.db), sum++;
    }
  }
  c.db /= std::max(sum, 1);
  c.slots = static_cast<double>(sl.counts().read - half.read) / static_cast<double>(std::max<uint64_t>(sl.counts().slots - half.slots, 1));
  for (const auto &[k, p] : truth) {
    const double t = begin + static_cast<double>(k) * T;
    if (c.ratio != kRatio && std::abs(t - c.seconds / 2 - 0.25) < 0.3) // (it says so in its next sync packet)
      continue;
    if (t < (c.later > 0 ? c.seconds / 2 : c.from + 0.1) || t > c.seconds - 0.05 || (c.hole && std::abs(t - c.seconds / 2 - 0.03) < 0.06) || (c.other && t > c.seconds / 2 - 0.05 && t < c.seconds / 2 + 0.1 + c.back) || (c.retune && t > c.seconds / 2 - 0.05 && t < c.seconds / 2 + 1.05 + c.back))
      continue;
    (asked.count(k) ? c.asked : c.sent)++, (asked.count(k) ? c.answers : c.read) += got.count(k) > 0;
  }
}

int main(int argc, char **argv) { // [a part of the names of the cases to run]
  // ("test phrase": its UID ends in an odd byte or an even one, as said by what follows)
  std::vector<Case> cases;
  const char *odd = nullptr, *even = nullptr;
  for (const char *p : {"test phrase", "other bench b", "a third one", "bench four", "number five"})
    (uid_of_phrase(p)[5] & 1 ? odd : even) = p;
  for (const int rate : {500, 333, 250, 150, 100, 50})
    cases.push_back({.name = "plain", .rate = rate, .phrase = rate % 100 ? odd : even, .seconds = rate == 50 ? 7. : 4.});
  cases.push_back({.name = "mirrored", .rate = 500, .phrase = even});
  cases.push_back({.name = "not mirrored", .rate = 500, .phrase = odd});
  cases.push_back({.name = "weak later: 0 dB over 5 MHz of noise", .rate = 500, .phrase = odd, .later = 0.7F, .least = 0.97});
  cases.push_back({.name = "weaker later: -4 dB", .rate = 500, .phrase = odd, .later = 1.12F, .least = 0.5});
  cases.push_back({.name = "weak later: -9 dB", .rate = 50, .phrase = odd, .seconds = 9, .later = 2.F, .least = 0.9});
  cases.push_back({.name = "emitter", .rate = 500, .phrase = odd, .emitter = true, .answers_least = 0.8, .least = 0.97});
  cases.push_back({.name = "hole", .rate = 500, .phrase = even, .hole = true});
  cases.push_back({.name = "retune", .rate = 500, .phrase = odd, .retune = true});
  cases.push_back({.name = "retune", .rate = 100, .phrase = odd, .seconds = 7, .retune = true});
  cases.push_back({.name = "weak later, another link's sync packets beside it", .rate = 500, .phrase = odd, .seconds = 64, .later = 3.2F, .beside = 0.4, .answers_least = 0.7, .least = 0.9});
  cases.push_back({.name = "weak later, another link beside it", .rate = 500, .phrase = odd, .seconds = 28, .later = 2.4F, .beside = 200, .answers_least = 0.8});
  cases.push_back({.name = "another transmitter later", .rate = 100, .phrase = even, .seconds = 18, .other = odd});
  cases.push_back({.name = "folded 4 times, another transmitter later", .rate = 250, .phrase = odd, .seconds = 16, .other = even, .whole = true, .both = true});
  cases.push_back({.name = "wide switches", .rate = 250, .phrase = odd, .wide = true});
  // (uneven as a real radio: the clock)
  cases.push_back({.name = "uneven, weak later: 0 dB", .rate = 500, .phrase = odd, .later = 0.7F, .wide = true, .ratio = 4, .after = 55e-6, .silent = 1, .answers_least = 0, .least = 0.97});
  cases.push_back({.name = "uneven, weak later, then half answers", .rate = 250, .phrase = even, .later = 1.12F, .wide = true, .ratio = 4, .after = 55e-6, .silent = 0.5F, .least = 0.95});
  cases.push_back({.name = "uneven, 1 in 2, then answers", .rate = 500, .phrase = odd, .later = 0.7F, .ratio = 2, .after = 55e-6, .least = 0.95});
  cases.push_back({.name = "uneven, 1 in 2, then half answers", .rate = 500, .phrase = odd, .ratio = 2, .after = 55e-6, .silent = 0.5F, .silent_first = 0, .least = 0.95});
  cases.push_back({.name = "uneven, 1 in 4, then 1 in 2 with answers", .rate = 500, .phrase = odd, .ratio = 2, .after = 55e-6, .silent = 0.1F, .first_ratio = 4, .least = 0.9});
  cases.push_back({.name = "uneven, 1 in 2 with answers, then 1 in 4 without", .rate = 333, .phrase = even, .ratio = 4, .after = 55e-6, .silent = 1, .silent_first = 0.1F, .first_ratio = 2, .answers_least = 0, .least = 0.95});
  cases.push_back({.name = "uneven, weak later: -4 dB, half answers", .rate = 100, .phrase = odd, .seconds = 7, .later = 1.12F, .ratio = 4, .after = 55e-6, .silent = 0.5F, .least = 0.95});
  cases.push_back({.name = "uneven, weak later: -9 dB", .rate = 50, .phrase = odd, .seconds = 14, .later = 2.F, .ratio = 4, .after = 55e-6, .silent = 0.5F, .least = 0.9});
  cases.push_back({.name = "uneven, folded 4 times, weak later", .rate = 500, .phrase = odd, .seconds = 3, .later = 1.4F, .ratio = 4, .after = 55e-6, .silent = 0.3F, .whole = true, .both = true, .least = 0.95});
  for (const double by : {0.28, -0.28})
    for (const int rate : {500, 333, 150})
      cases.push_back({.name = by > 0 ? "uneven, its beat jumps later" : "uneven, its beat jumps back", .rate = rate, .phrase = odd, .ratio = rate == 333 ? 2 : 4, .after = 55e-6, .silent = rate == 333 ? 0.5F : 0.1F, .silent_first = 0.1F, .jump = by, .least = 0.93});
  cases.push_back({.name = "answers in every second slot later", .rate = 500, .phrase = odd, .ratio = 2});
  cases.push_back({.name = "12 dB louder later", .rate = 500, .phrase = odd, .louder = 4});
  cases.push_back({.name = "answers 7 dB under the noise of 5 MHz", .rate = 500, .phrase = odd, .answer = 0.063F, .answers_least = 0.8});
  cases.push_back({.name = "answers at -13 dB", .rate = 50, .phrase = odd, .seconds = 24, .answer = 0.032F});
  cases.push_back({.name = "whole band, answers at -8 dB", .rate = 250, .phrase = odd, .seconds = 3, .whole = true, .answer = 0.0141F});
  cases.push_back({.name = "folded 4 times", .rate = 500, .phrase = odd, .seconds = 3, .whole = true, .both = true});
  cases.push_back({.name = "folded 4 times, mirrored", .rate = 333, .phrase = even, .retune = true, .whole = true, .both = true});
  cases.push_back({.name = "folded 4 times, weak later: -4 dB in 5 MHz", .rate = 500, .phrase = odd, .seconds = 3, .later = 2.2F, .whole = true, .both = true});
  cases.push_back({.name = "folded 4 times, emitter", .rate = 500, .phrase = odd, .emitter = true, .whole = true, .both = true, .answers_least = 0.8, .least = 0.95});
  cases.push_back({.name = "folded 4 times, emitter in every packet", .rate = 500, .phrase = odd, .emitter = true, .often = true, .whole = true, .both = true, .answers_least = 0.5, .least = 0.95});
  cases.push_back({.name = "whole band", .rate = 500, .phrase = odd, .seconds = 2, .whole = true});
  cases.push_back({.name = "whole band, holes before the packets later", .rate = 250, .phrase = odd, .seconds = 3, .holes = true, .whole = true});
  cases.push_back({.name = "whole band, mirrored", .rate = 333, .phrase = even, .seconds = 3, .retune = true, .whole = true});
  cases.push_back({.name = "whole band, weak later: -4 dB in 5 MHz", .rate = 500, .phrase = odd, .seconds = 2, .later = 4.5F, .whole = true});
  // ExpressLRS 4. (At 100 and 333 Hz its answers are not read: they are not laid out as 3's)
  const auto four = [&](Case c) { c.ota = 4, c.answers_least = mode_for(c.rate)->bytes == kFullBytes ? 0 : c.answers_least, cases.push_back(c); };
  for (const int rate : {500, 333, 250, 150, 100, 50})
    four({.name = "ExpressLRS 4", .rate = rate, .phrase = rate % 100 ? odd : even, .seconds = rate == 50 ? 9. : 4.});
  four({.name = "ExpressLRS 4, weak later: -4 dB", .rate = 500, .phrase = odd, .later = 1.12F, .least = 0.5});
  four({.name = "ExpressLRS 4, weak later: -9 dB", .rate = 50, .phrase = odd, .seconds = 11, .later = 2.F, .least = 0.9});
  four({.name = "ExpressLRS 4, emitter", .rate = 500, .phrase = odd, .emitter = true, .answers_least = 0.8, .least = 0.97});
  four({.name = "ExpressLRS 4, hole", .rate = 250, .phrase = even, .hole = true});
  four({.name = "ExpressLRS 4, retune", .rate = 500, .phrase = odd, .retune = true});
  four({.name = "ExpressLRS 4, retune", .rate = 100, .phrase = odd, .seconds = 7, .retune = true});
  for (const int ratio : {2, 4, 8, 16})
    four({.name = ratio == 2 ? "ExpressLRS 4, answers alike in every 2nd slot later" : ratio == 4 ? "ExpressLRS 4, answers alike in every 4th slot later" : ratio == 8 ? "ExpressLRS 4, answers alike in every 8th slot later" : "ExpressLRS 4, answers alike in every 16th slot later",
          .rate = ratio == 4 ? 250 : ratio == 16 ? 150 : 500, .phrase = odd, .ratio = ratio, .alike = true});
  four({.name = "ExpressLRS 4, answers alike in every 2nd slot later", .rate = 333, .phrase = odd, .ratio = 2, .alike = true});
  four({.name = "ExpressLRS 4, answers alike in every 2nd slot later", .rate = 50, .phrase = odd, .seconds = 9, .ratio = 2, .alike = true});
  four({.name = "ExpressLRS 4, uneven, 1 in 4, then 1 in 2 with answers", .rate = 500, .phrase = odd, .ratio = 2, .after = 55e-6, .silent = 0.1F, .first_ratio = 4, .least = 0.9});
  four({.name = "ExpressLRS 4, uneven, 1 in 2 with answers alike, then 1 in 8 with some", .rate = 250, .phrase = even, .ratio = 8, .after = 55e-6, .silent = 0.5F, .silent_first = 0.1F, .first_ratio = 2, .least = 0.95, .alike = true});
  four({.name = "ExpressLRS 4, another transmitter of 4 later", .rate = 250, .phrase = even, .seconds = 12, .other = odd});
  four({.name = "ExpressLRS 4, one of 3 later", .rate = 500, .phrase = even, .seconds = 12, .other = odd, .other_ota = 3});
  cases.push_back({.name = "ExpressLRS 3, one of 4 later", .rate = 500, .phrase = even, .seconds = 18, .other = odd, .other_ota = 4}); // (heard half as often: only every other packet counts)
  four({.name = "ExpressLRS 4, the same phrase with 3 later", .rate = 150, .phrase = odd, .seconds = 12, .other = odd, .other_ota = 3});
  four({.name = "ExpressLRS 4, folded 4 times", .rate = 500, .phrase = odd, .seconds = 3, .whole = true, .both = true});
  four({.name = "ExpressLRS 4, folded 4 times, weak later: -4 dB in 5 MHz", .rate = 333, .phrase = even, .seconds = 3, .later = 2.2F, .whole = true, .both = true});
  four({.name = "ExpressLRS 4, whole band", .rate = 250, .phrase = odd, .seconds = 3, .whole = true});
  four({.name = "ExpressLRS 4, whole band, answers alike in every 2nd slot later", .rate = 500, .phrase = odd, .seconds = 3, .ratio = 2, .whole = true, .alike = true});
  // The binding phrase typed in: followed from the first sync packet on, with no hops heard first
  for (const int v : {3, 4})
    for (const int rate : {500, 150, 50})
      cases.push_back({.name = v == 4 ? "ExpressLRS 4, its phrase typed in" : "its phrase typed in", .rate = rate, .phrase = odd, .seconds = rate == 50 ? 9. : 4., .ota = v, .typed = odd});
  four({.name = "ExpressLRS 4, another phrase typed in", .rate = 500, .phrase = odd, .typed = even});
  cases.push_back({.name = "another phrase typed in", .rate = 250, .phrase = odd, .typed = even});
  four({.name = "ExpressLRS 4, folded 4 times, its phrase typed in", .rate = 333, .phrase = even, .seconds = 3, .whole = true, .both = true, .typed = even});
  four({.name = "ExpressLRS 4, one of 3 later, whose phrase is typed in", .rate = 500, .phrase = even, .seconds = 12, .other = odd, .other_ota = 3, .typed = odd});
  // A hole that was not counted, or a retune with stamps a slot off: the packets come whole slots later than their counter says. None may come out
  // with another's counter (with "wide" switches it says which switch a packet has), and the slots are read again from the next sync packet on.
  // (A whole hop later the place in the hop fits: the first hop can lie on the same 5 MHz, so a few come out before one is seen that does not)
  cases.push_back({.name = "wide switches, all a slot later", .rate = 500, .phrase = odd, .seconds = 8, .wide = true, .jump = 1});
  cases.push_back({.name = "wide switches, all 2 slots later", .rate = 250, .phrase = even, .seconds = 8, .wide = true, .jump = 2});
  cases.push_back({.name = "wide switches, all a hop later", .rate = 500, .phrase = odd, .seconds = 8, .wide = true, .jump = 4, .strays = 8});
  cases.push_back({.name = "all a slot later", .rate = 250, .phrase = even, .seconds = 8, .jump = 1, .strays = 2});
  four({.name = "ExpressLRS 4, all a slot later", .rate = 500, .phrase = odd, .seconds = 8, .jump = 1});
  // ExpressLRS 4, its order among the last of the 32768 that are made, and the Scanner wrong about the channel of some packets: as soon as 3
  const char *late = "made up 1"; // (order 31710)
  four({.name = "ExpressLRS 4, one of the last orders", .rate = 500, .phrase = late, .by = 1.2});
  four({.name = "ExpressLRS 4, one of the last orders, 5 % said on another channel", .rate = 500, .phrase = late, .seconds = 6, .astray = 0.05, .by = 1.6});
  cases.push_back({.name = "5 % said on another channel", .rate = 500, .phrase = odd, .astray = 0.05, .by = 1});
  cases.push_back({.name = "wide switches, 5 % said on another channel", .rate = 250, .phrase = odd, .wide = true, .astray = 0.05});
  four({.name = "ExpressLRS 4, its sync packets name another rate", .rate = 500, .phrase = odd, .says = 250});
  if (argc > 1)
    std::erase_if(cases, [&](const Case &c) { return !std::strstr(c.name, argv[1]); });
  {
    std::vector<Case *> todo; // the longest first
    for (Case &c : cases)
      todo.push_back(&c);
    std::stable_sort(todo.begin(), todo.end(), [](const Case *x, const Case *y) { return x->seconds > y->seconds; });
    std::atomic<size_t> next{0};
    std::vector<std::thread> t;
    for (size_t k = 0; k < 10; k++)
      t.emplace_back([&] {
        for (size_t i; (i = next++) < todo.size();)
          run(*todo[i]);
      });
    for (std::thread &x : t)
      x.join();
  }
  int failed = 0;
  for (const Case &c : cases) {
    const bool ok = c.says ? c.from == 0 && c.wrong == 0 : (c.by <= 0 || c.from <= c.by) && c.from > 0 && c.sent > 50 && c.read >= c.least * c.sent && c.wrong == 0 && c.twice == 0 && c.miscounted <= c.strays && (c.after <= 0 || c.slots >= c.least) && c.answers >= c.answers_least * c.asked && std::abs(c.db_last - c.db_first - 20 * std::log10(c.louder)) < (c.later > 0 ? 99 : 2) && (!c.retune || (c.back > 0 && c.back < 1)) && (!c.other || (c.back > 0 && c.back < 7));
    failed += !ok;
    std::printf("%s %3d Hz, %s: %d of %d read (%.1f %%), %d wrong, %d twice, %.0f dB; known from %.2f s", ok ? "ok  " : "FAIL", c.rate, c.name, c.read, c.sent, 100. * c.read / std::max(c.sent, 1), c.wrong, c.twice, c.db, c.from);
    std::printf("; answers %d of %d (the Scanner alone %d); by slots %.1f %%", c.answers, c.asked, c.found, 100 * c.slots);
    if (c.miscounted)
      std::printf("; %d with another packet counter", c.miscounted);
    std::printf(c.retune ? ", again %.2f s after the retune\n" : c.other ? ", the other one %.2f s after the change\n" : "\n", c.back);
  }
  std::printf(failed ? "%d FAILED\n" : "ok\n", failed);
  return failed != 0;
}
