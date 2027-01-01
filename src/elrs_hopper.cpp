// SPDX-License-Identifier: GPL-2.0-only
#include "elrs_hopper.h"

#include <algorithm>
#include <cmath>

namespace fpv {
using namespace studio::elrs;

namespace {
constexpr double kReach = 8.9;     // MHz to each side: as far as the receiver's own filter leaves it whole
constexpr double kMargin = 0.2e-3; // s: before a packet begins it is there
constexpr double kEvery = 10, kFor = 0.1; // s: so often, and so long, the Scanner hears a link that is followed without it
constexpr int kLowest = 2407, kHighest = 2472, kStep = 5;
} // namespace

void ElrsHopper::feed(const int8_t *iq, size_t n, uint64_t sample, double utc_end, std::vector<Packet> &pk, int link) {
  const uint64_t first = (sample + 3) / 4, end = (sample + n + 3) / 4; // (every fourth, by their own numbers: a hole does not shift them)
  if (_next != ~0ull && first > _next)
    _scan.gap(first - _next), _slots.gap(first - _next, true);
  _next = end, _t = static_cast<double>(end) / kFoldFs;
  // ElrsSlots::kShift: ten of them are once round
  static const auto turn = [] {
    std::array<std::complex<float>, 10> t;
    for (size_t k = 0; k < t.size(); k++)
      t[k] = std::complex<float>(std::polar(1.0 / 64, 2 * M_PI * static_cast<double>(k) * ElrsSlots::kShift / kFoldFs));
    return t;
  }();
  _few.resize(end - first);
  const int8_t *x = iq + 2 * (4 * first - sample);
  for (size_t i = 0, k = first % 10; i < _few.size(); i++, x += 8, k = k == 9 ? 0 : k + 1) {
    const float re = x[0], im = x[1], c = turn[k].real(), s = turn[k].imag();
    _few[i] = {re * c - im * s, re * s + im * c};
  }
  pk.clear();
  // (ExpressLRS 4: the Scanner knows a packet by the link's counter, which it goes on counting by its own clock: unchecked for two minutes that can be wrong, and a
  // link lost then is never found again if it sends no sync packets, as an armed radio with its telemetry at "Disarmed")
  if (_slots.follows() < 0 || (!late && (scans || _t > _last + kMissed || std::fmod(_t, kEvery) < kFor)))
    _scan.feed(_few.data(), _few.size(), _t, utc_end, pk);
  else
    _scan.gap(_few.size());
  _slots.feed(_few.data(), nullptr, _few.size(), _t, utc_end, pk, link);
  if (const uint64_t n_read = _slots.counts().read; n_read != _read)
    _read = n_read, _last = _t;
}

bool ElrsHopper::tune(Tune &t) {
  if (_slots.follows() < 0) {
    _sure = 0;
    if (_mhz == kHome)
      return false;
    t = {0, _mhz = kHome};
    return true;
  }
  const auto hears = [](int mhz, int channel) { return std::abs(channel_mhz(channel) - mhz) <= kReach; };
  for (int i = 0;; i++) {
    const ElrsSlots::Hop h = _slots.hop(i);
    if (h.t > _t + kAhead)
      return false;
    if (h.t < _sure + 1e-3)
      continue;
    _sure = h.t;
    if (hears(_mhz, h.channel))
      continue;
    // There, and where the most of the next ones are heard too
    int most = 0;
    for (int mhz = kLowest; mhz <= kHighest; mhz += kStep) {
      int k = 0;
      while (k < 12 && hears(mhz, _slots.hop(i + k).channel))
        k++;
      if (k > most)
        most = k, _mhz = mhz;
    }
    const double by = h.t - std::min(kMargin, h.quiet / 2);
    t = {by > _t ? static_cast<uint64_t>(by * kFs) : 0, _mhz};
    return true;
  }
}

} // namespace fpv
