// SPDX-License-Identifier: GPL-2.0-only
// Offline: a made ExpressLRS 3 transmitter over the whole band, and a receiver as the AIC8800D80 is: 20 MHz of it, 4 bits, and up to 1.9 ms lost at each tune.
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

// scans: ElrsHopper::scans, once it follows
static bool follow(int rate, double ppm, const char *phrase, double wobble, bool scans) {
  constexpr double fs = ElrsHopper::kFs;
  const double secs = rate <= 100 ? 14 : 8;
  const Mode &m = *mode_for(rate);
  const Uid uid = uid_of_phrase(phrase);
  const auto seq = hop_sequence(uid, 3);
  const uint16_t seed16 = static_cast<uint16_t>((uid[4] << 8 | uid[5]) ^ 3);
  const bool mirrored = !(uid[5] & 1);
  const double period = m.slot_us * 1e-6 * fs * (1 + ppm * 1e-6);
  std::mt19937 rng(static_cast<unsigned>(rate));
  std::normal_distribution<float> g(0, 0.25f);
  std::uniform_real_distribution<double> u(0, 1);
  std::vector<cf> hiss(1 << 20), burst;
  std::vector<int8_t> x(2 * 30976);
  for (auto &v : hiss) v = {g(rng), g(rng)};
  ElrsHopper h;
  double slip = 0; // the chip's sample numbers fall behind at each tune: it counts the hole in 256s, cut off twice, and not its recorder's start (MEASURED: 4 to 6 us each)
  uint64_t said = 0;
  std::vector<Packet> pk;
  long slot = -1, wrong = 0, read = 0, at0 = -1, last = -1, longest = 0, tunes = 0;
  double work = 0;
  std::vector<int> sticks;
  int mhz = ElrsHopper::kHome, chan = 0;
  double start = 0;
  std::vector<std::pair<uint64_t, int>> told; // (when it hears there, where)
  for (uint64_t t = 0; static_cast<double>(t) < secs * fs;) {
    // A tune: the packet begun is lost, and then some. The stream goes on with a block of its own
    size_t n = x.size() / 2;
    if (!told.empty() && told[0].first < t + n + static_cast<uint64_t>(1.3e-3 * fs)) // (so long it hears nothing: MEASURED, the middle one. Packets are cut off by it: none may come out wrong)
      mhz = told[0].second, t = std::max(t, told[0].first), told.erase(told.begin()), slip += ((u(rng) + u(rng)) * 12.8e-6 - 6.5e-6) * fs;
    for (size_t i = 0; i < n; i++) {
      const uint64_t now = t + i;
      while (static_cast<double>(now) >= 1000 + static_cast<double>(slot + 1) * period) { // the transmitter's next slot
        slot++;
        const int nonce = static_cast<int>(slot & 255), index = static_cast<int>(slot / m.hop_every % kHopLength);
        chan = seq[static_cast<size_t>(index)], start = 1000 + static_cast<double>(slot) * period;
        uint8_t b[kFullBytes] = {0};
        const bool full = m.bytes == kFullBytes, answer = nonce % 8 == 0;
        int stick = -1;
        if (chan == kSyncChannel && slot % m.hop_every == m.hop_every - 1) {
          const uint8_t s[kBytes] = {kSync, static_cast<uint8_t>(index), static_cast<uint8_t>(nonce), 5 << 1 | 1, uid[3], uid[4], uid[5], 0};
          std::copy(s, s + kBytes, b);
        } else {
          stick = static_cast<int>(rng() % 1024);
          const uint64_t w = static_cast<uint64_t>(stick) | 512ull << 10 | 100ull << 20 | 900ull << 30;
          for (int j = 0; j < 5; j++) b[1 + j] = static_cast<uint8_t>(w >> (8 * j));
        }
        if (full) {
          const uint16_t c = crc16(b, 11, seed16);
          b[11] = static_cast<uint8_t>(c), b[12] = static_cast<uint8_t>(c >> 8);
        } else set_crc(b, seed16 & 0x3FFF);
        sticks.push_back(answer ? -2 : stick);
        burst.clear();
        // (made only where it is heard: where the receiver is now, or for the block after a tune)
        const double off = (channel_mhz(chan) - mhz) * 1e6 - 20e3;
        if (!answer && std::abs(off) < 9.9e6) {
          std::vector<int> syms;
          symbols_from_bytes(b, m, syms);
          burst = elrs_burst(m, syms, fs, (mirrored ? -1 : 1) * off, 0, 1, 0);
          if (mirrored) for (auto &v : burst) v = std::conj(v);
        }
      }
      cf v = hiss[(now + now / hiss.size() * 7919) % hiss.size()];
      const double k = static_cast<double>(now) - start;
      if (k >= 0 && k < static_cast<double>(burst.size())) v += burst[static_cast<size_t>(k)];
      const auto four = [](float a) { return static_cast<int8_t>(std::clamp(std::floor(a * 4), -8.f, 7.f) * 16 + 8); };
      x[2 * i] = four(v.real()), x[2 * i + 1] = four(v.imag());
    }
    t += n;
    timespec a, b;
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &a);
    said = static_cast<uint64_t>(static_cast<double>(t) - slip);
    h.scans = scans;
    h.feed(x.data(), n, said - n, static_cast<double>(t) / fs, pk, -1);
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &b);
    work += static_cast<double>(b.tv_sec - a.tv_sec) + 1e-9 * static_cast<double>(b.tv_nsec - a.tv_nsec);
    for (const Packet &p : pk) {
      if (p.nonce < 0 || h.slots().follows() < 0) continue;
      const long k = slot - static_cast<uint8_t>(slot - p.nonce); // (which one it was: the nearest to the newest)
      if (k < 0 || k <= last) continue;
      if (at0 < 0) at0 = k, last = k;
      read++, longest = std::max(longest, k - last - 1), last = k;
      int c[4];
      sticks_of(m.bytes == kFullBytes ? p.full : p.bytes, c);
      if (p.type == kSticks) wrong += sticks[static_cast<size_t>(k)] != c[0];
    }
    for (ElrsHopper::Tune to; h.tune(to);) {
      const double by = to.by ? static_cast<double>(to.by) + slip + (u(rng) - 0.5) * 2 * wobble * fs : static_cast<double>(t) + 3e-3 * fs;
      told.push_back({static_cast<uint64_t>(by), to.mhz}), tunes++;
    }
  }
  const auto c = h.slots().counts();
  const long due = at0 < 0 ? 0 : (slot - at0 + 1) - (slot / 8 - at0 / 8);
  const double share = due ? 100.0 * static_cast<double>(read) / static_cast<double>(due) : 0, least = rate <= 100 ? 97 : rate <= 150 ? 91 : 75;
  const bool ok = h.slots().follows() == (seed16 & 0x3FFF) && !wrong && share > least && static_cast<double>(at0) * period < 6 * fs;
  std::printf("%s %3d Hz %+.0f ppm, tunes out by %.1f ms%s: reads from %.2f s on, %ld of %ld (%.1f %%; its own count %llu of %llu), at most %ld in a row missed, %ld tunes, %ld wrong; %.1f %% of a core\n", ok ? "ok  " : "FAIL", rate, ppm, 1e3 * wobble, scans ? "" : ", no search",
              static_cast<double>(at0) * period / fs, read, due, share, static_cast<unsigned long long>(c.read), static_cast<unsigned long long>(c.slots), longest, tunes, wrong, 100 * work / secs);
  return ok;
}

int main() {
  std::vector<std::future<bool>> all;
  for (const int rate : {50, 100, 150, 250, 333, 500})
    for (const bool scans : {true, false})
      all.push_back(std::async(std::launch::async, follow, rate, rate % 100 ? 12.0 : -12.0, rate % 100 ? "test phrase" : "another phrase", scans ? 0.0 : 0.3e-3, scans));
  bool ok = true;
  for (auto &a : all) ok &= a.get();
  return !ok;
}
