// SPDX-License-Identifier: GPL-2.0-only
// A camera's clock for its sound is not ours, and can be off by 1 % (MEASURED with one: 0.75 %): played as it comes, a piece would be missing or too much
// every 2 s, and heard. Here each block is made a little longer or shorter (at most 2 %), so that the sound goes on without a break and keeps to its times.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace fpv {

class SoundPace {
public:
  // A block of 48 kHz mono which is to be heard at `at` (s). Comes back with its new length, and `at` where it goes: right after the one before
  std::vector<int16_t> run(const int16_t *s, size_t n, double &at) {
    if (_anew = !_begun || std::abs(at - _next) > 0.1; _anew) // (the first, or one after a real gap)
      _begun = true, _next = at, _at = 0;
    std::vector<int16_t> o = longer(s, n, std::clamp(0.05 * (at - _next) * kRate / static_cast<double>(std::max<size_t>(n, 1)), -0.02, 0.02));
    at = _next, _next += static_cast<double>(o.size()) / kRate;
    return o;
  }
  bool anew() const { return _anew; } // the last block: not right after the one before

  // ... only this, of any rate: a block, longer by this part of it (shorter: under 0), which goes on from the one before
  std::vector<int16_t> longer(const int16_t *s, size_t n, double by) {
    const double step = 1 - by; // (samples in for one out)
    _in.resize(3); // the last three of the block before, and this one
    _in.insert(_in.end(), s, s + n);
    std::vector<int16_t> o;
    o.reserve(n + n / 40 + 2);
    for (; _at < static_cast<double>(n); _at += step) { // (a curve through four of them, between the middle two)
      const auto i = static_cast<size_t>(_at);
      const float x = static_cast<float>(_at - static_cast<double>(i)), a = _in[i], b = _in[i + 1], c = _in[i + 2], d = _in[i + 3];
      o.push_back(static_cast<int16_t>(std::clamp(std::lround(b + 0.5f * x * (c - a + x * (2 * a - 5 * b + 4 * c - d + x * (3 * (b - c) + d - a)))), -32768l, 32767l)));
    }
    _at -= static_cast<double>(n);
    _in.erase(_in.begin(), _in.end() - 3);
    return o;
  }

private:
  static constexpr double kRate = 48000;
  std::vector<int16_t> _in;
  double _at = 0, _next = 0;
  bool _begun = false, _anew = false;
};

} // namespace fpv
