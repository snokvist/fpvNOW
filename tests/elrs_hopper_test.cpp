// SPDX-License-Identifier: GPL-2.0-only
// Offline: a made ExpressLRS 3 transmitter over the whole band, and a receiver as the AIC8800D80 is: 20 MHz of it, 4 bits, and up to 1.9 ms lost at each tune.
#include <algorithm>
#include <cstdio>
#include <future>
#include <mutex>
#include <random>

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

static bool follow(int rate, double ppm, const char *phrase, double wobble) {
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
  std::vector<cf> hiss(1 << 20), burst, x(30976);
  for (auto &v : hiss) v = {g(rng), g(rng)};
  ElrsHopper h;
  std::vector<ElrsHopper::Slot> slots;
  long slot = -1, wrong = 0, sent = 0, read = 0, at0 = -1, dark = 0, longest = 0;
  std::vector<int> sticks;
  int mhz = ElrsHopper::kHome, chan = 0;
  double start = 0;
  std::vector<std::pair<uint64_t, int>> told; // (when it hears there, where)
  for (uint64_t t = 0; static_cast<double>(t) < secs * fs;) {
    // A tune: the packet begun is lost, and then some. The stream goes on with a block of its own
    size_t n = x.size();
    if (!told.empty() && told[0].first < t + n + static_cast<uint64_t>(0.4e-3 * fs)) // (0.4 ms: so long it hears nothing at least)
      mhz = told[0].second, t = std::max(t, told[0].first), told.erase(told.begin());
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
      const auto four = [](float a) { return (std::clamp(std::floor(a * 4), -8.f, 7.f) + 0.5f) / 4; };
      x[i] = {four(v.real()), four(v.imag())};
    }
    slots.clear();
    h.feed(x.data(), n, t, mhz, slots);
    t += n;
    for (const auto &s : slots) {
      // (which one it was, its counter says: the nearest to the newest)
      const long k = slot - static_cast<uint8_t>(slot - s.nonce);
      if (s.telemetry || k < 0) continue;
      if (at0 < 0) at0 = k;
      sent++, read += s.ok, dark = s.ok ? 0 : dark + 1, longest = std::max(longest, dark);
      if (s.ok && s.type == kSticks) wrong += sticks[static_cast<size_t>(k)] != (m.bytes == kFullBytes ? [&] { int c[4]; sticks_of(s.full, c); return c[0]; }() : s.sticks[0]);
    }
    for (ElrsHopper::Tune to; h.tune(to);) {
      const double by = to.by ? static_cast<double>(to.by) + (u(rng) - 0.5) * 2 * wobble * fs : static_cast<double>(t) + 3e-3 * fs;
      told.push_back({static_cast<uint64_t>(by), to.mhz});
    }
  }
  const auto c = h.counts();
  const auto st = h.status();
  const double share = sent ? 100.0 * static_cast<double>(read) / static_cast<double>(sent) : 0;
  const double least = rate <= 100 ? 97 : rate <= 250 ? 80 : 72;
  const bool ok = h.state() == ElrsHopper::State::Follows && st.rate_hz == rate && !wrong && share > least && st.locks == 1;
  std::printf("%s %3d Hz %+.0f ppm, tunes out by %.1f ms: learned %.2f s after the sync packet, %ld of %ld read (%.1f %%), at most %ld in a row missed, %llu hops with %llu tunes, %ld wrong\n", ok ? "ok  " : "FAIL", rate, ppm, 1e3 * wobble,
              c.learned_s, read, sent, share, longest, static_cast<unsigned long long>(c.hops), static_cast<unsigned long long>(c.tunes), wrong);
  return ok;
}

int main() {
  std::vector<std::future<bool>> all;
  for (const int rate : {50, 100, 150, 250, 333, 500})
    for (const double wobble : {0.0, 0.5e-3})
      all.push_back(std::async(std::launch::async, follow, rate, rate % 100 ? 12.0 : -12.0, rate % 100 ? "test phrase" : "another phrase", wobble));
  bool ok = true;
  for (auto &a : all) ok &= a.get();
  return !ok;
}
