// SPDX-License-Identifier: GPL-2.0-only
// Offline: a made ExpressLRS transmitter that hops, and a receiver that hears only the channel the Follower had it tune to.
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <deque>
#include <functional>
#include <future>
#include <mutex>
#include <random>
#include <semaphore>

#include "elrs_burst.h"
#include "../src/elrs_follow.h"

using namespace studio::elrs;

static std::atomic<int> g_fail{0};
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); g_fail++; } } while (0)

// The radio's Model Match: for model n a sync packet's last byte is changed by ~n in its low 6 bits; -1: it is off
struct Models {
  int first = -1, then = -1; // then: from 2.5 s on
};
// Its version, before it was away and after; the switch mode; and what else it does
struct Version {
  int first = 3, then = 3;
  int mode = -1;     // (-1: 3.x's as ever)
  bool next = false; // its first sync packets name another rate, as before it goes to that
  // Its receiver answers, this much before the slot's time (s; 0: there is none), on the same carrier and as loud, in ExpressLRS 4 with no type to tell it by
  double early = 0;
  int ratio = 0;        // from 2 s on: 2: every second slot is its receiver's, and the sync packet that said so was missed. -1: the radio says "none", and its receiver has not heard it.
                        // -2: 1:2 at first, then 1:8, then 1:64, and its receiver has heard of neither
  double since = 2;     // (s, instead of 2)
  bool silent = false;  // "no telemetry", and from 1.5 s on no sync packet; a packet is missed every 2 s. From 18.5 s on its receiver answers again: we have missed what said so
  bool alternate = false; // 16 channels: the sticks only in every second packet, and one packet in 100 is missed
  bool restart = false; // after 2.5 s the radio begins anew, elsewhere in the hop order but on the same channels' beat
  int slip = 0;         // ... or its counter is so many slots on from then, as after samples that were lost and not counted
  bool cut = false;     // every 50th packet's last two symbols are lost, zeros in their place: not to be read by what is left
  bool soon = false;    // its sync packets are second in their hop, not last: it is not on 4's channel for the rest of that
  bool other = false; // a link of the other version and another phrase is on the air as well
  int only = 0;       // the version it is asked for
};
static const int kNumber4[][2] = {{50, 21}, {100, 23}, {150, 24}, {250, 27}, {333, 28}, {500, 29}};

// weak: once the link is found, its packets are this many times weaker. jitter: s, each packet that much early or late, or on time. by: samples a feed
static void follow(int rate, float weak, double ppm, bool away, const char *phrase = "test phrase", double jitter = 0, size_t by = 8192, Models models = {}, Version v = {}) {
  const float noise = 0.4f;
  const double fs = 5e6, off = 0.4e6;
  const Mode &m = *mode_for(rate);
  const Uid uid = uid_of_phrase(phrase);
  const bool mirrored = !(uid[5] & 1); // (its chirps run the other way)
  int ota = v.first;
  const auto seed16 = [&] { return static_cast<uint16_t>((uid[4] << 8 | uid[5]) ^ (ota == 4 ? 4 << 8 : 3)); };
  const std::array<uint8_t, kHopLength> seqs[2] = {hop_sequence(uid, 3), hop_sequence(uid, 4)};
  const int mode = v.mode >= 0 ? v.mode : rate == 333, number = std::find_if(std::begin(kNumber4), std::end(kNumber4), [&](const int *r) { return r[0] == rate; })[0][1];
  int syncs = 0, answered = 0, late_sticks = 0;
  double low = 0, longest = 0; // where the last sticks were, and the longest time without
  long first = -1, changed = -1, jump = 0; // the first slot given; the one from which the ratio is another; the restart's
  const double lead = std::max(jitter, v.early);
  // (the other link: only its sync packets, on both sync channels, 3 times stronger)
  std::vector<std::complex<float>> beside;
  Follower f(uid, fs, off, v.only);
  std::mt19937 rng(static_cast<unsigned>(rate));
  std::normal_distribution<float> g(0, noise);
  std::vector<std::complex<float>> hiss(1 << 18);
  for (auto &v : hiss) v = {g(rng), g(rng)};
  const double period = m.slot_us * 1e-6 * fs * (1 + ppm * 1e-6), secs = away ? 9 : v.silent ? 21 : v.since + 3;
  int tuned = Follower::waits_on(v.only), sent = 0, read = 0, wrong = 0, tlm = 0;
  std::deque<Follower::Hop> todo;
  std::vector<Follower::Slot> slots;
  std::vector<Follower::Hop> hops;
  std::vector<std::complex<float>> burst, x(by);
  long slot = -1;
  double start = 0;
  int chan = 0, stick = 0, model = models.first; // model: the last sync packet's
  std::vector<int> told;
  bool on = false;
  std::vector<int> sticks;
  for (uint64_t t = 0; static_cast<double>(t) < secs * fs; t += x.size()) {
    const bool gone = away && static_cast<double>(t) > 3 * fs && static_cast<double>(t) < 5.5 * fs;
    for (size_t i = 0; i < x.size(); i++) {
      const uint64_t now = t + i;
      while (!todo.empty() && todo.front().at <= now) tuned = todo.front().channel, todo.pop_front();
      if (static_cast<double>(now) >= 1000 + (static_cast<double>(slot + 1) - lead / (m.slot_us * 1e-6)) * period) { // the transmitter's next slot
        slot++;
        if (v.restart && !jump && static_cast<double>(t) > 2.5 * fs && slot % m.hop_every == 0) jump = 80 * m.hop_every;
        if (v.slip && static_cast<double>(t) > 2.5 * fs) jump = v.slip;
        if (v.ratio == 2 && changed < 0 && static_cast<double>(t) > v.since * fs && slot % m.hop_every == 1) changed = slot;
        const int nonce = static_cast<int>((slot + jump) & 255), index = static_cast<int>((slot + jump) / m.hop_every % kHopLength);
        const bool answer = v.early > 0 && nonce % (v.ratio == -2 || (v.ratio == 2 && changed >= 0) ? 2 : 8) == 0 && (!v.silent || static_cast<double>(t) > 18.5 * fs);
        if (gone) ota = v.then;
        const uint16_t seed = seed16() & 0x3FFF;
        chan = seqs[ota - 3][static_cast<size_t>(index)], start = 1000 + (static_cast<double>(slot) + (slot % 3 - 1) * jitter / (m.slot_us * 1e-6)) * period;
        start -= answer ? v.early * fs : 0;
        const bool quiet = v.silent && static_cast<double>(t) > 1.5 * fs;
        on = (nonce % 8 != 0 || (answer && slot >= 8) || v.silent) && !gone && slot != changed && !(v.alternate && slot > 400 && slot % 100 == 1) && !(v.silent && slot % 1000 == 1);
        uint8_t b[kFullBytes] = {0};
        const bool full = m.bytes == kFullBytes;
        bool strange = false;
        if (chan == (ota == 4 ? kSyncChannel4 : kSyncChannel) && (slot + jump) % m.hop_every == (v.soon ? 1 : m.hop_every - 1) && !answer && !quiet && (v.ratio != 2 || changed < 0)) { // a sync packet; telemetry 1:8
          model = static_cast<double>(t) < 2.5 * fs ? models.first : models.then;
          if (v.ratio == -1 && static_cast<double>(t) > 2 * fs) changed = slot;
          if (v.ratio == -2) changed++; // (0: 1:2, 1: 1:8, then 1:64)
          const uint8_t how = static_cast<uint8_t>((v.ratio == -2 ? (changed == 0 ? 7 : changed == 1 ? 5 : 2) << 1 : v.silent || (v.ratio == -1 && changed >= 0) ? 0 : 5 << 1) | (mode & 1) | (ota == 4 ? mode >> 1 << 7 : 0));
          const bool wrong_rate = v.next && syncs++ < (rate <= 100 ? 1 : 2); // (50 Hz's number, or 150's)
          const uint8_t s[kBytes] = {kSync, static_cast<uint8_t>(index), static_cast<uint8_t>(nonce), ota == 4 ? static_cast<uint8_t>(!wrong_rate ? number : rate == 50 ? 24 : 21) : how, ota == 4 ? how : uid[3], uid[4],
                                     static_cast<uint8_t>(uid[5] ^ (model < 0 ? 0 : ~model & 63)), 0};
          std::copy(s, s + kBytes, b);
          if (!full) set_crc(b, seed);
        } else if (answer) { // link statistics: -45 dBm, quality 100
          b[full ? 1 : 2] = 45, b[full ? 3 : 4] = 100, b[full ? 4 : 5] = 40;
          if (!full) set_crc(b, static_cast<uint16_t>(seed ^ nonce));
        } else {
          stick = static_cast<int>(rng() % 1024);
          const uint64_t w = static_cast<uint64_t>(stick) | 512ull << 10 | 100ull << 20 | 900ull << 30;
          for (int j = 0; j < 5; j++) b[1 + j] = static_cast<uint8_t>(w >> (8 * j));
          if (full) b[6] = static_cast<uint8_t>(stick >> 2), b[10] = 77;
          else set_crc(b, static_cast<uint16_t>(seed ^ (ota == 4 ? nonce : ((slot + jump) % m.hop_every + 1) << 8))); // (3: "wide" switches; 4: the counter)
        }
        if (v.alternate && !answer && b[0] == 0 && slot % 2) b[0] = 0x40; // (the other channels)
        if (full) { // (its CRC takes all 16 bits of the seed)
          strange = slot % 97 == 96; // (one of a link whose seed differs in the first bit only)
          const uint16_t c = crc16(b, 11, static_cast<uint16_t>(seed16() ^ (ota == 4 && b[0] != kSync ? nonce : 0) ^ strange << 15));
          b[11] = static_cast<uint8_t>(c), b[12] = static_cast<uint8_t>(c >> 8);
        }
        sticks.push_back(strange ? -2 : answer ? -3 : b[0] & 0x43 && full ? -1 : b[0] & 3 ? -1 : stick);
        told.push_back(on ? model : -9);
        if (v.other && slot % 5 == 0) {
          const Uid u = uid_of_phrase("a neighbour");
          const int o = ota == 4 ? 3 : 4;
          uint8_t y[kFullBytes] = {kSync, 80, static_cast<uint8_t>(nonce), static_cast<uint8_t>(o == 4 ? number : 5 << 1), o == 4 ? uint8_t{5 << 1} : u[3], u[4], u[5], 0};
          const uint16_t q = static_cast<uint16_t>((u[4] << 8 | u[5]) ^ (o == 4 ? 4 << 8 : 3)), c = crc16(y, 11, q);
          if (full) y[11] = static_cast<uint8_t>(c), y[12] = static_cast<uint8_t>(c >> 8);
          else set_crc(y, q & 0x3FFF);
          std::vector<int> sy;
          symbols_from_bytes(y, m, sy);
          beside = elrs_burst(m, sy, fs, ((u[5] & 1) ? 1 : -1) * (off + (o == 4 ? -1e6 : 0)), 0, 1, 0);
          if (!(u[5] & 1)) for (auto &w : beside) w = std::conj(w);
        } else beside.clear();
        std::vector<int> syms;
        symbols_from_bytes(b, m, syms);
        burst = elrs_burst(m, syms, fs, (mirrored ? -1 : 1) * (off - 30e3), 0, 1, 0);
        if (mirrored)
          for (auto &v : burst) v = std::conj(v);
      }
      x[i] = hiss[(now + now / hiss.size() * 7919) % hiss.size()];
      const double u = static_cast<double>(now) - start;
      if (!f.status().locked && u >= 0 && u < static_cast<double>(beside.size())) x[i] += 3.f * beside[static_cast<size_t>(u)];
      // (it waits on 3.x's sync channel, and hears 4's 1 MHz beside it)
      if (on && tuned == kSyncChannel && chan == kSyncChannel4 && !f.status().locked && u >= 0 && u < static_cast<double>(burst.size()))
        x[i] += burst[static_cast<size_t>(u)] * std::polar(1.f, static_cast<float>(std::fmod(-2 * M_PI * 1e6 / fs * static_cast<double>(now), 2 * M_PI)));
      else if (on && tuned == chan && u >= 0 && u < static_cast<double>(burst.size())) x[i] += (f.status().locked ? 1 / weak : 1.f) * burst[static_cast<size_t>(u)];
      if (v.cut && slot % 50 == 7 && u >= static_cast<double>(burst.size()) - (0.3e-3 + 2 * m.symbol_s()) * fs && u < static_cast<double>(burst.size())) x[i] = 0; // (elrs_burst: 0.3 ms after it)
    }
    slots.clear(), hops.clear();
    f.feed(x.data(), x.size(), slots, hops);
    for (const auto &h : hops) {
      if (h.at == 0) todo.clear();
      if (h.at && h.at <= t + x.size()) { // a radio is not there at once when it is told late
        todo.clear(), todo.push_back({t + x.size() + static_cast<uint64_t>(0.015 * fs), h.channel});
        continue;
      }
      CHECK(h.at == 0 || todo.empty() || h.at > todo.back().at || todo.back().at <= t + x.size() + 0.015 * fs);
      todo.push_back(h);
    }
    CHECK(todo.size() <= 32);
    for (const auto &s : slots) {
      const long k = std::lround((static_cast<double>(s.at) - 1000) / period);
      CHECK(std::abs(static_cast<double>(s.at) - 1000 - static_cast<double>(k) * period) < 0.1e-3 * fs + 0.5 * jitter * fs);
      tlm += s.telemetry;
      if (v.cut && k % 50 == 7) CHECK(!s.ok);
      if (s.telemetry) CHECK(k % 8 == 0 || v.early > 0 || (v.slip && static_cast<double>(s.at) > 2.5 * fs)); // (one that has slipped: until it is found again)
      if (s.telemetry && v.slip && static_cast<double>(s.at) > (secs - 1.5) * fs) CHECK((k + v.slip) % 8 == 0);
      if (v.slip && &s == &slots.back() && f.status().locks == 2) CHECK(s.nonce == static_cast<uint8_t>(k + v.slip)); // (from the slot of that sync packet on)
      if (first < 0) {
        first = k;
        if (v.soon) CHECK(s.ok || s.telemetry); // (none that it could not hear)
      }
      if (v.early > 0 && sticks[static_cast<size_t>(k)] == -3) { // (never as sticks, nor anywhere near them in the clock)
        answered++;
        CHECK(!s.ok);
        continue;
      }
      if ((v.alternate || v.slip) && s.ok && s.type == kSticks) longest = low > 0 ? std::max(longest, static_cast<double>(s.at) - low) : 0, low = static_cast<double>(s.at);
      late_sticks += s.ok && s.type == kSticks && static_cast<double>(s.at) > (secs - 1) * fs;
      if (s.ok) { // said right after its end, not when its time is over
        CHECK(static_cast<double>(t + x.size()) - (1000 + (static_cast<double>(k) + (k % 3 - 1) * jitter / (m.slot_us * 1e-6)) * period + m.burst_s() * fs) < static_cast<double>(x.size()) + 0.1e-3 * fs);
        CHECK(std::abs(s.dbfs - 10 * std::log10(1 / (weak * weak) + 2 * noise * noise)) < 0.7f);
        CHECK(std::abs(s.cfo_hz + 30e3f) < (rate == 500 ? 11e3f : 9e3f)); // (500 Hz: it is told in steps of 1.6 kHz)
      }
      CHECK(!s.ok || sticks[static_cast<size_t>(k)] != -2);
      if (s.ok) CHECK(s.model == told[static_cast<size_t>(k)] && s.switches == mode); // (from the sync packet itself on)
      if (s.ok && s.type == kSticks && m.bytes == kBytes) wrong += s.sticks[0] != sticks[static_cast<size_t>(k)] || s.sticks[1] != 512;
      if (s.ok && s.type == kSticks && m.bytes == kFullBytes) {
        int ch[4];
        sticks_of(s.full, ch);
        wrong += ch[0] != sticks[static_cast<size_t>(k)] || ch[1] != 512 || s.full[6] != ch[0] >> 2 || s.full[10] != 77;
      }
    }
  }
  const auto st = f.status();
  sent = static_cast<int>(st.sent), read = static_cast<int>(st.read);
  std::printf("%d.x %3d Hz, %.0f times weaker, %+.0f ppm%s: %d of %d read, quality %d %%, clock %+.1f ppm, locks %u\n", st.ota, rate, static_cast<double>(weak), ppm, away ? ", away for 2.5 s" : "",
              read, sent, st.quality, st.clock_ppm, st.locks);
  CHECK(st.locked && st.rate_hz == rate && st.tlm_ratio == (v.ratio == -2 ? 64 : v.ratio == -1 || v.silent ? 0 : 8) && st.switches == mode && st.ota == (away ? v.then : v.first) && (tlm > 0 || v.silent) && wrong == 0);
  CHECK(st.model == models.then);
  CHECK(st.locks == (away || v.restart || v.slip ? 2u : 1u));
  // (from its first sync packet on, some 20 ms later; not from one that names another rate)
  if (v.first == 4 && !(rate == 500 && mirrored)) CHECK(v.next ? first > 80 * m.hop_every : static_cast<double>(first) * period < 0.12 * fs);
  if (v.early > 0) CHECK(answered > 20);
  if (v.first == 4 && !v.next) CHECK(late_sticks > (v.alternate ? 0.3 : 0.4) * rate); // (every second slot at the least)
  if (v.alternate) CHECK(longest < 9 * period);
  if (v.slip) CHECK(longest < 0.2 * fs); // (no search for its next sync packet)
  CHECK(sent > (v.early > 0 || v.restart || v.slip ? 0.2 : 0.4) * rate && read + (v.ratio == 2) + (v.cut ? sent / 40 : 0) >= (rate >= 333 || m.bytes == kFullBytes ? 0.97 * sent : sent)); // (packets before its first hop do not count. 333 and 500 Hz are at their limit in
  // this noise; and at 100 and 333 Hz some are not this link's)
  CHECK(jitter > 0 || std::abs(st.clock_ppm - ppm) < 8);
}

namespace studio {
std::mutex &fftw_plan_mutex() { // (in fpvnow: src/elrs_links.cpp)
  static std::mutex m;
  return m;
}
} // namespace studio

// Another link whose UID differs in the bits that a model match may change: it is not taken for ours
static void neighbour(int rate, int ota = 3) {
  const Uid uid = uid_of_phrase("test phrase");
  const Mode &m = *mode_for(rate);
  std::vector<Follower::Slot> slots;
  std::vector<Follower::Hop> hops;
  for (const int other : {0, 2}) { // (0: ours, so that this says something)
    const uint8_t last = static_cast<uint8_t>(uid[5] ^ other);
    uint8_t b[kFullBytes] = {kSync, 0, 7, 5 << 1, uid[3], uid[4], last, 0};
    if (ota == 4) b[3] = static_cast<uint8_t>(std::find_if(std::begin(kNumber4), std::end(kNumber4), [&](const int *r) { return r[0] == rate; })[0][1]), b[4] = 5 << 1;
    const int with = ota == 4 ? 4 << 8 : 3;
    if (m.bytes == kFullBytes) {
      const uint16_t c = crc16(b, 11, static_cast<uint16_t>((uid[4] << 8 | last) ^ with));
      b[11] = static_cast<uint8_t>(c), b[12] = static_cast<uint8_t>(c >> 8);
    } else {
      set_crc(b, static_cast<uint16_t>(((uid[4] << 8 | last) ^ with) & 0x3FFF));
    }
    std::vector<int> syms;
    symbols_from_bytes(b, m, syms);
    for (const int only : {0, 3, 4}) { // (asked for one version, it does not take the other)
      Follower g(uid, 5e6, 0.4e6, only);
      for (unsigned i = 0; i < 4 && !g.status().locked; i++) {
        auto x = elrs_burst(m, syms, 5e6, 0.4e6 + 1e6 * ((ota == 4 ? kSyncChannel4 : kSyncChannel) - Follower::waits_on(only)), 0.4f, i, 5e-3);
        g.feed(x.data(), x.size(), slots, hops);
      }
      CHECK(g.status().locked == (!other && (!only || only == ota)));
    }
    if (ota == 4 && !other) { // (one that says it is elsewhere in the order than on the channel it was heard on)
      b[1] = 1;
      if (m.bytes == kFullBytes) {
        const uint16_t c = crc16(b, 11, static_cast<uint16_t>((uid[4] << 8 | last) ^ with));
        b[11] = static_cast<uint8_t>(c), b[12] = static_cast<uint8_t>(c >> 8);
      } else {
        set_crc(b, static_cast<uint16_t>(((uid[4] << 8 | last) ^ with) & 0x3FFF));
      }
      symbols_from_bytes(b, m, syms);
      Follower h(uid, 5e6, 0.4e6);
      for (unsigned i = 0; i < 4; i++) {
        auto x = elrs_burst(m, syms, 5e6, 0.4e6 - 1e6, 0.4f, i, 5e-3);
        h.feed(x.data(), x.size(), slots, hops);
      }
      CHECK(!h.status().locked);
    }
  }
}

int main() {
  for (const int ota : {3, 4}) {
  const auto q = hop_sequence(uid_of_phrase("test phrase"), ota);
  for (int b = 0; b < kHopLength; b += kChannels) { // every channel once a block, the sync channel first
    uint64_t seen[2] = {0, 0};
    for (int i = 0; i < kChannels; i++) seen[q[static_cast<size_t>(b + i)] / 64] |= 1ull << q[static_cast<size_t>(b + i)] % 64;
    CHECK(q[static_cast<size_t>(b)] == (ota == 4 ? kSyncChannel4 : kSyncChannel) && seen[0] == ~0ull && seen[1] == 0xFFFF);
  }
  }
  std::vector<std::future<void>> all; // (four at a time: other tests may run meanwhile, and measure times)
  std::counting_semaphore<4> room(4);
  const auto run = [&](std::function<void()> f) { all.push_back(std::async(std::launch::async, [&room, f = std::move(f)] { room.acquire(), f(), room.release(); })); };
  run([] { follow(500, 1, 0, false, "test phrase", 0, 8192, {}, {.first = 4, .then = 4, .early = 0.03e-3, .silent = true}); }); // (the longest first)
  run([] { follow(500, 1, 0, false, "test phrase", 0, 8192, {}, {.first = 4, .then = 4, .early = 1e-6, .ratio = 2, .since = 13}); }); // (long after it was found)
  for (const int rate : {50, 100, 150, 250, 333}) run([=] { follow(rate, 1, 0, false); });
  run([] { follow(50, 4, 20, false); }); // 7 dB under the noise of the 5 MHz
  run([] { follow(50, 1, -20, true); });
  run([] { follow(150, 2, 20, false, "other phrase"); }); // a UID that ends in an even byte
  run([] { follow(250, 1, 0, false, "test phrase", 0.15e-3); }), run([] { follow(500, 1, 0, false, "other phrase", 0, 700); });
  // The radio's Model Match, of model 0, 5 and 62, and changed while linked
  for (const int rate : {50, 100, 150, 250, 333, 500})
    for (const int model : {0, 5}) run([=] { follow(rate, 1, 0, false, "test phrase", 0, 8192, {model, model}); });
  run([] { follow(250, 1, 0, false, "test phrase", 0, 8192, {-1, 5}); }), run([] { follow(333, 1, 0, false, "test phrase", 0, 8192, {5, -1}); });
  run([] { follow(150, 1, 0, true, "other phrase", 0, 8192, {62, 5}); });
  // ExpressLRS 4: each rate and switch mode, plain and mirrored, Model Match; from one version to the other; a sync packet that names the next rate;
  // a link of the other version beside it
  for (const int rate : {50, 100, 150, 250, 333, 500}) {
    const bool full = mode_for(rate)->bytes == kFullBytes;
    for (int mode = 0; mode < (full ? 3 : 2); mode++)
      run([=] { follow(rate, 1, 0, false, mode ? "test phrase" : "other phrase", 0, 8192, {mode ? 5 : -1, mode ? 5 : -1}, {.first = 4, .then = 4, .mode = mode}); });
    run([=] { follow(rate, 1, 0, false, "test phrase", 0, 8192, {}, {.first = 4, .then = 4, .next = true}); });
    for (const int first : {3, 4})
      run([=] { follow(rate, 1, 0, false, "test phrase", 0, 8192, {}, {.first = first, .then = first, .other = true}); });
  }
  run([] { follow(50, 4, 20, false, "test phrase", 0, 8192, {}, {.first = 4, .then = 4}); });
  // Its receiver's answers, which look like stick packets; early by less than can be told, and by as much as real ones are
  for (const int rate : {50, 100, 150, 250, 333, 500})
    for (const double early : {rate == 500 ? 1e-6 : 0.15e-3, 0.22e-3, 0.29e-3})
      for (const int ratio : {2, -1})
        run([=] { follow(rate, 1, 0, false, "test phrase", 0, 8192, {}, {.first = 4, .then = 4, .early = early, .ratio = ratio}); });
  for (const int rate : {250, 333, 500}) run([=] { follow(rate, 1, 0, false, "test phrase", 0, 8192, {}, {.first = 4, .then = 4, .restart = true}); });
  // ... and 3.x, whose sync packets say the counter and the place too: begun anew, or one slot on (at 333 Hz nothing else shows it: no place in the CRC)
  for (const int rate : {250, 333}) run([=] { follow(rate, 1, 0, false, "test phrase", 0, 8192, {}, {.restart = true}); }), run([=] { follow(rate, 1, 0, false, "test phrase", 0, 8192, {}, {.slip = 1}); }),
    run([=] { follow(rate, 1, 0, false, "test phrase", 0, 8192, {}, {.slip = 1, .soon = true}); }); // (that sync packet lies in a slot taken for its receiver's)
  run([] { follow(250, 1, 0, false, "test phrase", 0, 8192, {}, {.first = 4, .then = 4, .slip = 1}); });
  for (const int ota : {3, 4}) run([=] { follow(250, 1, 0, false, "test phrase", 0, 8192, {}, {.first = ota, .then = ota, .cut = true}); });
  run([] { follow(500, 1, 0, false, "test phrase", 0, 8192, {}, {.first = 4, .then = 4, .early = 0.02e-3, .ratio = -2}); });
  for (const int rate : {100, 333}) run([=] { follow(rate, 1, 0, false, "test phrase", 0, 8192, {}, {.first = 4, .then = 4, .mode = 1, .alternate = true}); });
  for (const int rate : {100, 250, 500}) run([=] { follow(rate, 1, 0, false, "test phrase", 0, 8192, {}, {.first = 4, .then = 4, .soon = true}); });
  run([] { follow(250, 1, 0, true, "test phrase", 0, 8192, {}, {.first = 3, .then = 4}); }), run([] { follow(333, 1, -20, true, "other phrase", 0, 8192, {-1, 5}, {.first = 4, .then = 3}); });
  // Asked for its version only: 4's is waited for on its own channel then
  for (const int rate : {50, 100, 150, 250, 333, 500})
    for (const int ota : {3, 4}) run([=] { follow(rate, 1, 0, false, rate == 150 ? "other phrase" : "test phrase", 0, 8192, {}, {.first = ota, .then = ota, .other = true, .only = ota}); });
  run([] { follow(250, 1, 0, true, "test phrase", 0, 8192, {}, {.first = 4, .then = 4, .only = 4}); }), run([] { follow(500, 1, 0, false, "test phrase", 0, 8192, {}, {.first = 4, .then = 4, .restart = true, .only = 4}); });
  run([] { follow(100, 1, 0, false, "test phrase", 0, 8192, {}, {.first = 4, .then = 4, .soon = true, .only = 4}); }), run([] { follow(50, 4, 20, false, "test phrase", 0, 8192, {}, {.first = 4, .then = 4, .only = 4}); });
  for (const int rate : {250, 333, 500}) run([=] { neighbour(rate); }), run([=] { neighbour(rate, 4); });
  for (auto &f : all) f.get();
  return g_fail ? 1 : 0;
}
