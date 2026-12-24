// SPDX-License-Identifier: GPL-2.0-only
#include "fm_sound.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace fpv {
namespace {

constexpr double kIn = 20e6, kCarrier = 6.5e6;
constexpr double kWidth = 80e3, kAudio = 15e3; // half the carrier's channel; the sound's band
constexpr float kFull = 50e3f;                  // the deviation that is full scale
constexpr float kDeemphasis = 50e-6f;           // (s; PAL's)
// How much the carrier's strength varies within a block, (deviation / mean)^2: noise alone 0.243 and more, a good carrier 0.01
// to 0.07, a weak one anything between. Over the first it is shut, and open (again) only under the second: a signal at the
// edge flickers less
constexpr double kShut = 0.23, kOpen = 0.15;

std::vector<double> low_pass(int taps, double cut, double rate) { // (a windowed sinc, its sum 1)
  std::vector<double> h(taps);
  double sum = 0;
  for (int k = 0; k < taps; k++) {
    const double x = 2 * cut / rate * (k - (taps - 1) / 2.0);
    h[k] = (x == 0 ? 1 : std::sin(M_PI * x) / (M_PI * x)) * (0.5 - 0.5 * std::cos(2 * M_PI * (k + 0.5) / taps));
    sum += h[k];
  }
  for (double &v : h)
    v /= sum;
  return h;
}

} // namespace

FmSound::FmSound() {
  const std::vector<double> h = low_pass(kMixTaps, kWidth, kIn), l = low_pass(kLowTaps, kAudio, kIn / kMix);
  for (int k = 0; k < kMixTaps; k++) {
    const double a = 2 * M_PI * kCarrier / kIn * k; // (a step of kMix samples is 26 whole turns: the mixer needs no phase)
    _mix_i.push_back(static_cast<float>(h[k] * std::cos(a))), _mix_q.push_back(static_cast<float>(-h[k] * std::sin(a)));
  }
  _low.assign(l.begin(), l.end());
}

void FmSound::skip(size_t n) {
  if (n == 0)
    return;
  _in.clear();
  _fm.insert(_fm.end(), std::min<size_t>(n, static_cast<size_t>(kIn / 10)) / kMix, 0.f); // (a long loss: a tenth of a second)
  _i = _q = 0;
}

void FmSound::feed(const float *d, size_t n, const std::function<void(const std::array<int16_t, kBlock> &, bool)> &out) {
  _in.insert(_in.end(), d, d + n);
  size_t at = 0;
  for (; at + kMixTaps <= _in.size(); at += kMix) {
    const float *x = _in.data() + at;
    // (four sums at a time of each: one would wait for itself at every step)
    static_assert(kMixTaps % 16 == 0);
    typedef float V __attribute__((vector_size(16)));
    V si[4] = {}, sq[4] = {};
    for (int k = 0; k < kMixTaps; k += 16)
      for (int j = 0; j < 4; j++) {
        V v, a, b;
        std::memcpy(&v, x + k + 4 * j, sizeof v), std::memcpy(&a, &_mix_i[k + 4 * j], sizeof a), std::memcpy(&b, &_mix_q[k + 4 * j], sizeof b);
        si[j] += v * a, sq[j] += v * b;
      }
    const V vi = si[0] + si[1] + (si[2] + si[3]), vq = sq[0] + sq[1] + (sq[2] + sq[3]);
    const float i = vi[0] + vi[1] + vi[2] + vi[3], q = vq[0] + vq[1] + vq[2] + vq[3];
    const bool first = _i == 0 && _q == 0; // (no angle to the one before)
    _fm.push_back(first ? 0.f : std::atan2(q * _i - i * _q, i * _i + q * _q) * static_cast<float>(kIn / kMix / (2 * M_PI)) / kFull);
    _i = i, _q = q;
    const double p = std::sqrt(i * i + q * q);
    _sum += p, _sum2 += p * p, _count++;
  }
  _in.erase(_in.begin(), _in.begin() + static_cast<std::ptrdiff_t>(at));
  const float a = 1 - std::exp(-1 / (kRate * kDeemphasis));
  for (at = 0; at + kLowTaps <= _fm.size(); at += kLow) {
    float s = 0;
    for (int k = 0; k < kLowTaps; k++)
      s += _fm[at + k] * _low[k];
    _level += a * (s - _level);
    _raw[_fill++] = _level;
    if (_fill < kBlock)
      continue;
    _fill = 0;
    const bool silent = !(_sum2 * _count < (1 + (_gain > 0 ? kShut : kOpen)) * _sum * _sum); // (so also if they are not numbers)
    const float to = silent ? 0.f : 1.f, step = (to - _gain) / kBlock; // (eased over the block: no click)
    for (int k = 0; k < kBlock; k++)
      _block[k] = static_cast<int16_t>(std::lround(32767 * std::clamp(_raw[k] * (_gain += step), -1.f, 1.f)));
    if (silent)
      _level = 0;
    _gain = to, _sum = _sum2 = 0, _count = 0;
    out(_block, silent);
  }
  _fm.erase(_fm.begin(), _fm.begin() + static_cast<std::ptrdiff_t>(at));
}

} // namespace fpv
