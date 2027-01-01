// SPDX-License-Identifier: GPL-2.0-only
#include "elrs_hopper.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <utility>

namespace fpv {
using namespace studio::elrs;

namespace {
constexpr double kReach = 8.9;     // MHz to each side: as far as the receiver's own filter leaves it whole
constexpr double kMargin = 0.2e-3; // s: before a packet begins it is there
constexpr double kEvery = 10, kFor = 0.1; // s: so often, and so long, the Scanner hears a link that is followed without it
constexpr double kOften = 0.25;            // s: ... with `scans`, for the others (made ones that were known already, at 50 Hz, were up to 3.3 s without a packet so, faster ones 1.5). All of the time took 39 % of a core on the board
constexpr double kAlone = 1;               // s without a packet of the link: then the middle alone
constexpr int kLowest = 2407, kHighest = 2472, kStep = 5;

// ElrsSlots::kShift: ten of them are once round
const auto kTurn = [] {
  std::array<std::complex<float>, 10> t;
  for (size_t k = 0; k < t.size(); k++)
    t[k] = std::complex<float>(std::polar(1.0 / 64, 2 * M_PI * static_cast<double>(k) * ElrsSlots::kShift / kFoldFs));
  return t;
}();

// A low pass of 2.5 MHz to each side, every fourth sample of it: what would fold onto 2440 to 2444 MHz is 27 dB down and more
constexpr int kTaps = 48;
const std::array<int16_t, kTaps> kPass = [] {
  std::array<double, kTaps> h;
  double all = 0;
  for (int i = 0; i < kTaps; i++) {
    const double u = i - (kTaps - 1) / 2.0, x = std::numbers::pi * 2 * 2.5e6 / ElrsHopper::kFs * u;
    all += h[static_cast<size_t>(i)] = std::sin(x) / x * (0.54 - 0.46 * std::cos(2 * std::numbers::pi * i / (kTaps - 1)));
  }
  std::array<int16_t, kTaps> to;
  for (size_t i = 0; i < kTaps; i++)
    to[i] = static_cast<int16_t>(std::lround(h[i] / all * 16384));
  return to;
}();
} // namespace

// As _few, of the middle: n samples, the first one taken is number `first` of every fourth, `skip` into them
void ElrsHopper::middle(const int8_t *iq, size_t n, uint64_t first, size_t skip) {
  _re.resize(kTaps + n), _im.resize(kTaps + n);
  for (size_t i = 0; i < n; i++)
    _re[kTaps + i] = iq[2 * i], _im[kTaps + i] = iq[2 * i + 1];
  _mid.resize(_few.size());
  for (size_t i = 0, k = first % 10; i < _mid.size(); i++, k = k == 9 ? 0 : k + 1) {
    const int16_t *re = &_re[skip + 4 * i + 1], *im = &_im[skip + 4 * i + 1]; // (up to this sample: 1.2 us later than in _few)
    int a = 0, b = 0;
    for (size_t j = 0; j < kTaps; j++)
      a += re[j] * kPass[j], b += im[j] * kPass[j];
    _mid[i] = std::complex<float>(static_cast<float>(a), static_cast<float>(b)) * (kTurn[k] / 8192.f); // (twice: its noise is as loud as the fold's then, and the Scanner's floor stays)
  }
}

void ElrsHopper::feed(const int8_t *iq, size_t n, uint64_t sample, double utc_end, std::vector<Packet> &pk, int link) {
  const uint64_t first = (sample + 3) / 4, end = (sample + n + 3) / 4; // (every fourth, by their own numbers: a hole does not shift them)
  if (_next != ~0ull && first > _next)
    _scan.gap(first - _next), _slots.gap(first - _next, true);
  _next = end, _t = static_cast<double>(end) / kFoldFs;
  _few.resize(end - first);
  const int8_t *x = iq + 2 * (4 * first - sample);
  for (size_t i = 0, k = first % 10; i < _few.size(); i++, x += 8, k = k == 9 ? 0 : k + 1) {
    const float re = x[0], im = x[1], c = kTurn[k].real(), s = kTurn[k].imag();
    _few[i] = {re * c - im * s, re * s + im * c};
  }
  pk.clear();
  // (ExpressLRS 4: the Scanner knows a packet by the link's counter, which it goes on counting by its own clock: unchecked for two minutes that can be wrong, and a
  // link lost then is never found again if it sends no sync packets, as an armed radio with its telemetry at "Disarmed")
  if (_slots.follows() < 0 || (!late && ((scans && all) || _t > _last + kMissed || std::fmod(_t, scans ? kOften : kEvery) < kFor)))
  {
    // (one that was followed a moment ago comes back anywhere: for that the fold is the better one, so by turns)
    const bool calm = _slots.follows() < 0 && _t > _heard + kAlone && (_t > _followed + 10 || std::fmod(_t, 1) < 0.5);
    if (calm != std::exchange(_calm, calm))
      _scan.gap(1); // (not 0: that says "nobody knows how many were lost", and it forgets when its links are due, by which it finds the weak ones)
    if (calm)
      middle(iq, n, first, 4 * first - sample);
    _scan.feed(calm ? _mid.data() : _few.data(), _few.size(), _t, utc_end, pk);
    for (const Packet &p : pk)
      if (link < 0 || p.seed == link)
        _heard = _t;
  } else {
    _scan.gap(_few.size());
  }
  for (size_t i = 0; i < kTaps && n >= kTaps; i++) // (the last ones, for the next block's middle())
    _re[i] = iq[2 * (n - kTaps + i)], _im[i] = iq[2 * (n - kTaps + i) + 1];
  _slots.feed(_few.data(), nullptr, _few.size(), _t, utc_end, pk, link);
  if (const int now = _slots.follows(); now >= 0) {
    // (another one than last: the Scanner would look for the one that is gone at each of its slots, for a minute. MEASURED beside the simulator: 95 % of a core with such a one, 72 without)
    // (Not with a link picked: then the Scanner hears next to nothing of it while it is followed, and what it forgets here would be missed when the link is lost)
    if (const int before = std::exchange(_which, now); scans && before >= 0 && before != now)
      _scan.gap(0);
    _followed = _t;
  }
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
