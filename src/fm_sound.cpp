// SPDX-License-Identifier: GPL-2.0-only
#include "fm_sound.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>

namespace fpv {
namespace {

constexpr double kIn = 20e6;
constexpr double kWidth = 80e3, kAudio = 15e3; // half the carrier's channel; the sound's band
constexpr float kFull = 50e3f;                  // the deviation that is full scale
constexpr float kDeemphasis = 50e-6f;           // (s; PAL's)
// How much the carrier's strength varies within a block, (deviation / mean)^2: noise alone 0.243 and more, a good carrier 0.01
// to 0.07, a weak one anything between. Over the first it is shut, and open (again) only under the second: a signal at the
// edge flickers less
constexpr double kShut = 0.23, kOpen = 0.15;
// A sample of the carrier is broken when it is this much weaker or stronger than lately, swings further than any sound does (of
// kFull), or changes faster: by more than a sound of 15 kHz can and than a noisy signal's do lately. Of noise alone over a
// tenth are; so with more than that broken, all of a block say whether it is shut
constexpr float kWeak = 0.35f, kStrong = 2, kSwing = 1.7f, kJump = 0.4f, kJumps = 6, kLately = 1 / 1250.f, kSlower = 0.1f;
// What clicks is a turn of the carrier too many or too few: 5 (samples x kFull) off the line. Less than half of one is noise
// about it, which the filter takes out better than a line does. The line's ends are the mean of kSide samples each: one alone may
// be far off, and made a click of its own. MEASURED: docs/measurements.md
constexpr float kClick = 2.5f;
constexpr size_t kSide = 12;
constexpr double kFew = 0.1;
constexpr int kLook = 4;    // blocks without a carrier, then the other one is tried: so long at most the sound is late after a dropout
constexpr int kLeast = 625; // samples of the carrier in a block, a quarter of it: fewer say nothing (the rest was lost)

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
  for (int m = 0; m < 2; m++)
    for (int k = 0; k < kMixTaps; k++) {
      const double a = 2 * M_PI * kCarriers[m] / kIn * k; // (a step of kMix samples is 26 or 24 whole turns: the mixer needs no phase)
      _mix[m].i.push_back(static_cast<float>(h[k] * std::cos(a))), _mix[m].q.push_back(static_cast<float>(-h[k] * std::sin(a)));
    }
  _low.assign(l.begin(), l.end());
}

void FmSound::skip(size_t n) {
  if (n == 0)
    return;
  // (what waits in _in goes with them, and has its place in the sound as they have)
  const size_t gone = _in.size() + std::min<size_t>(n - std::min(n, _drop), static_cast<size_t>(kIn / 10)); // (a long loss: a tenth of a second)
  _drop = n < _drop ? _drop - n : (kMix - gone % kMix) % kMix;
  _in.clear();
  for (size_t k = (gone + kMix - 1) / kMix; k > 0; k--)
    add(0, false), _lost = true;
  _i = _q = 0;
}

// A broken stretch with a click in it, and what is beside it, becomes a straight line; one that goes on for longer than kLongest runs out to 0
void FmSound::add(float v, bool good) {
  _fm.push_back(std::isfinite(v) ? v : 0.f);
  const size_t at = _fm.size() - 1;
  const auto level = [&](size_t from, size_t to) { // (one sample alone may be far off)
    float sum = 0;
    for (size_t k = from; k < to; k++)
      sum += _fm[k];
    return to > from ? sum / static_cast<float>(to - from) : 0.f;
  };
  const auto line = [&](size_t to, float end) { // over [_from, to)
    const float begin = level(_from - std::min(_from, kSide), _from), step = (end - begin) / static_cast<float>(to + 1 - _from);
    float turns = 0, most = 0, least = 0;
    for (size_t k = _from; k < to; k++)
      turns += _fm[k] - begin - step * static_cast<float>(k + 1 - _from), most = std::max(most, turns), least = std::min(least, turns);
    if (!_lost && most - least < kClick)
      return;
    for (size_t k = _from; k < to; k++)
      _fm[k] = begin + step * static_cast<float>(k + 1 - _from);
  };
  if (!good) {
    if (!_broken)
      _broken = true, _lost = false, _from = at - std::min(at, kBefore);
    _good = 0;
  } else if (_broken && ++_good >= kAfter + kSide) {
    line(at + 1 - kSide, level(at + 1 - kSide, at + 1));
    _broken = false;
  }
  if (_broken && _fm.size() - _from >= kLongest) {
    _lost = true, line(_fm.size(), 0);
    _from = _fm.size(), _good = 0;
  }
}

void FmSound::feed(const float *d, size_t n, const std::function<void(const std::array<int16_t, kBlock> &, bool)> &out) {
  const size_t drop = std::min(n, _drop);
  _drop -= drop;
  d += drop, n -= drop;
  // (_in: what was left, and as much of the new as the steps that begin in there reach; the others straight from d)
  const size_t left = _in.size();
  _in.insert(_in.end(), d, d + std::min<size_t>(n, kMixTaps));
  size_t at = 0;
  for (; at + kMixTaps <= left + n; at += kMix) {
    const float *x = at < left ? _in.data() + at : d + (at - left);
    // (four sums at a time of each: one would wait for itself at every step)
    static_assert(kMixTaps % 16 == 0);
    typedef float V __attribute__((vector_size(16)));
#ifdef __AVX2__ // (the same four, two to a vector)
    typedef float V8 __attribute__((vector_size(32)));
    V8 ei[2] = {}, eq[2] = {};
    for (int k = 0; k < kMixTaps; k += 16)
      for (int j = 0; j < 2; j++) {
        V8 v, a, b;
        std::memcpy(&v, x + k + 8 * j, sizeof v), std::memcpy(&a, &_mix[_at].i[k + 8 * j], sizeof a), std::memcpy(&b, &_mix[_at].q[k + 8 * j], sizeof b);
        ei[j] += v * a, eq[j] += v * b;
      }
    V si[4], sq[4];
    std::memcpy(si, ei, sizeof si), std::memcpy(sq, eq, sizeof sq);
#else
    V si[4] = {}, sq[4] = {};
    for (int k = 0; k < kMixTaps; k += 16)
      for (int j = 0; j < 4; j++) {
        V v, a, b;
        std::memcpy(&v, x + k + 4 * j, sizeof v), std::memcpy(&a, &_mix[_at].i[k + 4 * j], sizeof a), std::memcpy(&b, &_mix[_at].q[k + 4 * j], sizeof b);
        si[j] += v * a, sq[j] += v * b;
      }
#endif
    const V vi = si[0] + si[1] + (si[2] + si[3]), vq = sq[0] + sq[1] + (sq[2] + sq[3]);
    const float i = vi[0] + vi[1] + vi[2] + vi[3], q = vq[0] + vq[1] + vq[2] + vq[3];
    const bool first = _i == 0 && _q == 0; // (no angle to the one before)
    const float v = first ? 0.f : std::atan2(q * _i - i * _q, i * _i + q * _q) * static_cast<float>(kIn / kMix / (2 * M_PI)) / kFull;
    _i = i, _q = q;
    const float p = std::sqrt(i * i + q * q);
    const float jump = std::isfinite(v) ? std::fabs(v - std::exchange(_last, v)) : 1.f;
    const bool good = !first && std::fabs(v) < kSwing && jump < std::max(kJump, kJumps * _jump) && p > kWeak * _mean && p < kStrong * _mean;
    _jump += kLately * (_broken ? kSlower : 1.f) * (std::min(jump, 1.f) - _jump); // (slower in a broken stretch: it is not to pass for the usual)
    if (std::isfinite(p)) // (a much stronger one counts as kStrong: so it soon is the strength, if it stays)
      _mean = _mean > 0 ? _mean + kLately * (std::min(p, kStrong * _mean) - _mean) : p;
    add(v, good);
    _all.add(p);
    if (good)
      _whole.add(p);
  }
  if (at >= left)
    _in.assign(d + (at - left), d + n);
  else { // (a short block: not enough for all of them)
    _in.resize(left), _in.insert(_in.end(), d, d + n);
    _in.erase(_in.begin(), _in.begin() + static_cast<std::ptrdiff_t>(at));
  }
  const float a = 1 - std::exp(-1 / (kRate * kDeemphasis));
  const size_t ready = _broken ? _from : _fm.size() - std::min(_fm.size(), kBefore); // (the rest may still change)
  for (at = 0; at + kLowTaps <= ready; at += kLow) {
    float s = 0;
    for (int k = 0; k < kLowTaps; k++)
      s += _fm[at + k] * _low[k];
    _level += a * (s - _level);
    _raw[_fill++] = _level;
    if (_fill < kBlock)
      continue;
    _fill = 0;
    const Strength &c = _whole.n >= (1 - kFew) * _all.n ? _whole : _all;
    const bool silent = !(c.n >= kLeast && c.sum2 * c.n < (1 + (_gain > 0 ? kShut : kOpen)) * c.sum * c.sum); // (so also if they are not numbers)
    const float to = silent ? 0.f : 1.f, step = (to - _gain) / kBlock; // (eased over the block: no click)
    for (int k = 0; k < kBlock; k++)
      _block[k] = static_cast<int16_t>(std::lround(32767 * std::clamp(_raw[k] * (_gain += step), -1.f, 1.f)));
    if (silent)
      _level = 0;
    _quiet = silent ? _quiet + (c.n >= kLeast) : 0; // (one that was lost does not say that there is no carrier)
    _gain = to, _all = _whole = {};
    if (_quiet >= kLook) // (from the next samples on)
      _at = 1 - _at, _quiet = 0, _mean = 0;
    out(_block, silent);
  }
  _fm.erase(_fm.begin(), _fm.begin() + static_cast<std::ptrdiff_t>(at));
  if (_broken)
    _from -= at;
}

} // namespace fpv
