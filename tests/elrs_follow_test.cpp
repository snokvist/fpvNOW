// SPDX-License-Identifier: GPL-2.0-only
// Offline: a made ExpressLRS transmitter that hops, and a receiver that hears only the channel the Follower had it tune to.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <deque>
#include <mutex>
#include <random>

#include "elrs_burst.h"
#include "../src/elrs_follow.h"

using namespace studio::elrs;

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); g_fail++; } } while (0)

// weak: once the link is found, its packets are this many times weaker. jitter: s, each packet that much early or late, or on time. by: samples a feed
static void follow(int rate, float weak, double ppm, bool away, const char *phrase = "test phrase", double jitter = 0, size_t by = 8192) {
  const float noise = 0.4f;
  const double fs = 5e6, off = 0.4e6;
  const Mode &m = *mode_for(rate);
  const Uid uid = uid_of_phrase(phrase);
  const bool mirrored = !(uid[5] & 1); // (its chirps run the other way)
  const uint16_t seed = static_cast<uint16_t>(((uid[4] << 8 | uid[5]) ^ 3) & 0x3FFF);
  const auto seq = hop_sequence(uid);
  Follower f(uid, fs, off);
  std::mt19937 rng(static_cast<unsigned>(rate));
  std::normal_distribution<float> g(0, noise);
  std::vector<std::complex<float>> hiss(1 << 18);
  for (auto &v : hiss) v = {g(rng), g(rng)};
  const double period = m.slot_us * 1e-6 * fs * (1 + ppm * 1e-6), secs = away ? 9 : 5;
  int tuned = kSyncChannel, sent = 0, read = 0, wrong = 0, tlm = 0;
  std::deque<Follower::Hop> todo;
  std::vector<Follower::Slot> slots;
  std::vector<Follower::Hop> hops;
  std::vector<std::complex<float>> burst, x(by);
  long slot = -1;
  double start = 0;
  int chan = 0, stick = 0;
  bool on = false;
  std::vector<int> sticks;
  for (uint64_t t = 0; static_cast<double>(t) < secs * fs; t += x.size()) {
    const bool gone = away && static_cast<double>(t) > 3 * fs && static_cast<double>(t) < 5.5 * fs;
    for (size_t i = 0; i < x.size(); i++) {
      const uint64_t now = t + i;
      while (!todo.empty() && todo.front().at <= now) tuned = todo.front().channel, todo.pop_front();
      if (static_cast<double>(now) >= 1000 + (static_cast<double>(slot + 1) - jitter / (m.slot_us * 1e-6)) * period) { // the transmitter's next slot
        slot++;
        const int nonce = static_cast<int>(slot & 255), index = static_cast<int>(slot / m.hop_every % kHopLength);
        chan = seq[static_cast<size_t>(index)], start = 1000 + (static_cast<double>(slot) + (slot % 3 - 1) * jitter / (m.slot_us * 1e-6)) * period;
        on = nonce % 8 != 0 && !gone;
        uint8_t b[kFullBytes] = {0};
        const bool full = m.bytes == kFullBytes;
        bool strange = false;
        if (chan == kSyncChannel && slot % m.hop_every == m.hop_every - 1) { // a sync packet; telemetry 1:8
          const uint8_t s[kBytes] = {kSync, static_cast<uint8_t>(index), static_cast<uint8_t>(nonce), static_cast<uint8_t>(5 << 1 | (rate == 333)), uid[3], uid[4], uid[5], 0};
          std::copy(s, s + kBytes, b), b[7] = 0;
          if (!full) set_crc(b, seed);
        } else {
          stick = static_cast<int>(rng() % 1024);
          const uint64_t w = static_cast<uint64_t>(stick) | 512ull << 10 | 100ull << 20 | 900ull << 30;
          for (int j = 0; j < 5; j++) b[1 + j] = static_cast<uint8_t>(w >> (8 * j));
          if (full) b[6] = static_cast<uint8_t>(stick >> 2), b[10] = 77;
          else set_crc(b, static_cast<uint16_t>(seed ^ (slot % m.hop_every + 1) << 8)); // "wide" switches
        }
        if (full) { // (its CRC takes all 16 bits of the seed)
          strange = slot % 97 == 96; // (one of a link whose seed differs in the first bit only)
          const uint16_t c = crc16(b, 11, static_cast<uint16_t>((uid[4] << 8 | uid[5]) ^ 3 ^ strange << 15));
          b[11] = static_cast<uint8_t>(c), b[12] = static_cast<uint8_t>(c >> 8);
        }
        sticks.push_back(strange ? -2 : b[0] >> 0 & 3 ? -1 : stick);
        std::vector<int> syms;
        symbols_from_bytes(b, m, syms);
        burst = elrs_burst(m, syms, fs, (mirrored ? -1 : 1) * (off - 30e3), 0, 1, 0);
        if (mirrored)
          for (auto &v : burst) v = std::conj(v);
      }
      x[i] = hiss[(now + now / hiss.size() * 7919) % hiss.size()];
      const double u = static_cast<double>(now) - start;
      if (on && tuned == chan && u >= 0 && u < static_cast<double>(burst.size())) x[i] += (f.status().locked ? 1 / weak : 1.f) * burst[static_cast<size_t>(u)];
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
      if (s.telemetry) CHECK(k % 8 == 0);
      if (s.ok) { // said right after its end, not when its time is over
        CHECK(static_cast<double>(t + x.size()) - (1000 + (static_cast<double>(k) + (k % 3 - 1) * jitter / (m.slot_us * 1e-6)) * period + m.burst_s() * fs) < static_cast<double>(x.size()) + 0.1e-3 * fs);
        CHECK(std::abs(s.dbfs - 10 * std::log10(1 / (weak * weak) + 2 * noise * noise)) < 0.7f);
        CHECK(std::abs(s.cfo_hz + 30e3f) < 9e3f);
      }
      CHECK(!s.ok || sticks[static_cast<size_t>(k)] != -2);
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
  std::printf("%3d Hz, %.0f times weaker, %+.0f ppm%s: %d of %d read, quality %d %%, clock %+.1f ppm, locks %u\n", rate, static_cast<double>(weak), ppm, away ? ", away for 2.5 s" : "",
              read, sent, st.quality, st.clock_ppm, st.locks);
  CHECK(st.locked && st.rate_hz == rate && st.tlm_ratio == 8 && st.switches == (rate == 333) && tlm > 0 && wrong == 0);
  CHECK(st.locks == (away ? 2u : 1u));
  CHECK(sent > 0.4 * rate && read >= (rate >= 333 || m.bytes == kFullBytes ? 0.97 * sent : sent)); // (packets before its first hop do not count. 333 and 500 Hz are at their limit in
  // this noise; and at 100 and 333 Hz some are not this link's)
  CHECK(jitter > 0 || std::abs(st.clock_ppm - ppm) < 8);
}

namespace studio {
std::mutex &fftw_plan_mutex() { // (in fpvnow: src/elrs_links.cpp)
  static std::mutex m;
  return m;
}
} // namespace studio

int main() {
  const auto q = hop_sequence(uid_of_phrase("test phrase"));
  for (int b = 0; b < kHopLength; b += kChannels) { // every channel once a block, the sync channel first
    uint64_t seen[2] = {0, 0};
    for (int i = 0; i < kChannels; i++) seen[q[static_cast<size_t>(b + i)] / 64] |= 1ull << q[static_cast<size_t>(b + i)] % 64;
    CHECK(q[static_cast<size_t>(b)] == kSyncChannel && seen[0] == ~0ull && seen[1] == 0xFFFF);
  }
  for (const int rate : {50, 100, 150, 250, 333}) follow(rate, 1, 0, false);
  follow(50, 4, 20, false); // 7 dB under the noise of the 5 MHz
  follow(50, 1, -20, true);
  follow(150, 2, 20, false, "other phrase"); // a UID that ends in an even byte
  follow(250, 1, 0, false, "test phrase", 0.15e-3), follow(500, 1, 0, false, "other phrase", 0, 700);
  return g_fail ? 1 : 0;
}
