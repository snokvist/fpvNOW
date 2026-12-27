// SPDX-License-Identifier: GPL-2.0-only
#include "transmitter.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <random>

namespace sim {
namespace {

constexpr double kTau = 2 * std::numbers::pi;
constexpr double kPerUs = Transmitter::kFs / 1e6;
constexpr double kNtscFsc = 315e6 / 88, kPalFsc = 4433618.75;
constexpr float kSyncHz = 1.5e6f;   // the sync's depth on the carrier (transmitters': 1.3 to 2.0 MHz)
constexpr float kMiddle = 0.8f;     // the video level at which the carrier is on its own frequency
constexpr float kRms = 400;         // what comes in, signal and noise, in the receiver's counts of 2048: its gain is always right
constexpr int kWave = 4096, kSpan = 256; // (a turn's steps; samples of one place in the noise)
constexpr size_t kNoise = 1 << 19;

// Half of 40 MS/s: a half-band filter (every second tap is 0, the middle one 0.5), flat to 7 MHz
constexpr int kTaps = 31, kSide = 8, kPast = kTaps / 2;
std::array<float, kSide> half_band() {
  std::array<float, kSide> h{};
  double sum = 0;
  for (int i = 0; i < kSide; i++) {
    const double k = 2 * i + 1, w = 0.54 + 0.46 * std::cos(std::numbers::pi * k / (kTaps / 2 + 1));
    h[i] = static_cast<float>(std::sin(std::numbers::pi * k / 2) / (std::numbers::pi * k) * w);
    sum += 2 * h[i];
  }
  for (float &x : h)
    x *= static_cast<float>(0.5 / sum);
  return h;
}

// A symmetric low-pass over a line, v to out; v has N / 2 more on either side
template <int N> void smooth(const float *v, int n, const std::array<float, N> &h, float *__restrict out) {
  for (int k = 0; k < n; k++) {
    float s = h[N / 2] * v[k];
    for (int i = 0; i < N / 2; i++)
      s += h[i] * (v[k + i - N / 2] + v[k - i + N / 2]);
    out[k] = s;
  }
}
template <int N> std::array<float, N> low_pass(double sinc_hz, double gauss) { // (sinc_hz 0: a bell alone)
  std::array<float, N> h{};
  double sum = 0;
  for (int i = 0; i < N; i++) {
    const double k = i - N / 2, x = 2 * sinc_hz / Transmitter::kFs * k;
    sum += h[i] = static_cast<float>((x == 0 ? 1 : std::sin(std::numbers::pi * x) / (std::numbers::pi * x)) * std::exp(-k * k / (2 * gauss * gauss)));
  }
  for (float &x : h)
    x /= static_cast<float>(sum);
  return h;
}

} // namespace

Transmitter::Transmitter(Standard s, std::function<Image()> next)
    : _pal(s == Standard::Pal), _line_n(_pal ? 64 * kPerUs : 227.5 * kFs / kNtscFsc), _fsc((_pal ? kPalFsc : kNtscFsc) / kFs), _next(std::move(next)), _wave(kWave), _noise(kNoise + kSpan) {
  for (std::vector<float> &r : _rf)
    r.resize(kPast);
  for (int i = 0; i < kWave; i++)
    _wave[i] = std::polar(1.f, static_cast<float>(kTau * (i + 0.5) / kWave));
  std::mt19937 r(1);
  std::normal_distribution<float> g(0, std::numbers::sqrt2_v<float> / 2); // (its power: 1)
  for (std::complex<float> &x : _noise)
    x = {g(r), g(r)};
}

void Transmitter::pulse(float *v, int n, double from, double to) {
  constexpr double kEdge = 0.25; // (us, from end to end)
  const auto up = [](double t) { return t <= -kEdge / 2 ? 0 : t >= kEdge / 2 ? 1 : 0.5 + 0.5 * std::sin(std::numbers::pi * t / kEdge); };
  const int a = std::max(0, static_cast<int>((from - kEdge) * kPerUs)), b = std::min(n, static_cast<int>((to + kEdge) * kPerUs) + 2);
  for (int k = a; k < b; k++) {
    const double t = (k + _start) / kPerUs;
    v[k] -= static_cast<float>(up(t - from) * up(to - t));
  }
}

// The frame in half lines, from the first broad pulse of the field that begins with a line: that field's 312 (NTSC 262)
// lines, and the other's one more, whose first broad pulse is half way through its line 0. So the other's lines are half
// a line higher: the upper ones, the picture's even rows
void Transmitter::line() {
  const int halves = _pal ? 625 : 525, few = _pal ? 5 : 6, first = _pal ? 22 : 18, rows = _pal ? 288 : 242;
  const int second = (halves - 1) / 2; // (the other field's line 0)
  if (_line == 0 || _line == second)
    _image = _next();
  const int n = static_cast<int>(std::ceil(_line_n - _start));
  const size_t at = _video.size();
  _video.resize(at + static_cast<size_t>(n));
  float *v = _video.data() + at;
  std::fill(v, v + n, 0.f);

  const double half = _line_n / kPerUs / 2;
  bool blank = false;
  for (int k = 0; k < 2; k++) {
    const int h = 2 * _line + k, in = (h + few) % halves; // (half lines since the equalizing before a field)
    if (in >= 3 * few) {
      if (k == 0)
        pulse(v, n, 0, 4.7);
      continue;
    }
    blank = true;
    pulse(v, n, k * half, k * half + (in >= few && in < 2 * few ? half - 4.7 : 2.35));
  }
  if (!blank) {
    const double from = _pal ? 5.6 : 5.3, to = from + (_pal ? 10 / kPalFsc : 9 / kNtscFsc) * 1e6;
    const float u = _pal ? -0.35355f : -0.5f, w = !_pal ? 0 : _v_minus ? -0.35355f : 0.35355f;
    for (int k = static_cast<int>(from * kPerUs); k < static_cast<int>(to * kPerUs); k++) {
      const double p = kTau * (_colour + _fsc * k);
      v[k] += static_cast<float>(u * std::sin(p) + w * std::cos(p));
    }
    const bool upper = _line >= second;
    const int row = _line - (upper ? second : 0) - first;
    if (row >= 0 && row < rows && _image.px)
      picture(v, n, _image, std::min(_image.height - 1, (4 * row + (upper ? 1 : 3)) * _image.height / (4 * rows)), _v_minus);
  }
  _start = _start + n - _line_n;
  _colour = std::fmod(_colour + _fsc * n, 1.0);
  _v_minus = _pal && !_v_minus;
  _line = (_line + 1) % halves;
}

// (BT.601's line: 720 samples of 13.5 MHz, as many after the sync as the decoder has them: its video_std.h)
void Transmitter::picture(float *v, int n, const Image &im, int row, bool v_minus) {
  constexpr int kLuma = 11, kColour = 13, kPad = 8;
  static const auto luma = low_pass<kLuma>(5.2e6, 3.2);
  static const auto colour = low_pass<kColour>(0, 2.04); // (1.3 MHz)
  const float white = _pal ? 700.f / 300 : 100.f / 40;
  const double from = (_pal ? 132 : 122) / 13.5 * kPerUs, wide = 720 / 13.5 * kPerUs;
  const int k0 = static_cast<int>(from), m = std::min(static_cast<int>(wide) + 2, n - k0);
  // The row's Y, U and V, then each between its two nearest pixels
  const uint8_t *px = im.px + static_cast<size_t>(row) * static_cast<size_t>(im.width) * 4;
  _row.resize(static_cast<size_t>(im.width) * 3);
  float *ry = _row.data(), *ru = ry + im.width, *rv = ru + im.width;
  for (int i = 0; i < im.width; i++) {
    const float r = px[4 * i] * (white / 255), g = px[4 * i + 1] * (white / 255), b = px[4 * i + 2] * (white / 255), y = 0.299f * r + 0.587f * g + 0.114f * b;
    ry[i] = y, ru[i] = 0.493f * (b - y), rv[i] = 0.877f * (r - y);
  }
  for (auto *x : {&_y, &_u, &_v})
    x->resize(static_cast<size_t>(m + 2 * kPad)), std::fill_n(x->begin(), kPad + 2, 0.f), std::fill(x->end() - kPad - 4, x->end(), 0.f);
  _f.resize(static_cast<size_t>(m));
  float *y = _y.data() + kPad, *u = _u.data() + kPad, *w = _v.data() + kPad;
  const float a = static_cast<float>((k0 + _start - from) / wide * im.width) - 0.5f, by = static_cast<float>(im.width / wide), end = static_cast<float>(im.width) - 0.5f;
  for (int k = std::max(0, static_cast<int>(std::ceil((-0.5f - a) / by))); k < m && a + by * static_cast<float>(k) < end; k++) {
    const float x = std::clamp(a + by * static_cast<float>(k), 0.f, static_cast<float>(im.width - 1));
    const int i = static_cast<int>(x), j = i + (i + 1 < im.width);
    const float f = x - static_cast<float>(i);
    y[k] = ry[i] + f * (ry[j] - ry[i]), u[k] = ru[i] + f * (ru[j] - ru[i]), w[k] = rv[i] + f * (rv[j] - rv[i]);
  }
  smooth<kLuma>(y, m, luma, _f.data());
  for (int k = 0; k < m; k++)
    v[k0 + k] += _f[k];
  const auto turn = [&](double p) { return static_cast<uint32_t>(static_cast<int64_t>(p * 4294967296.0)); };
  const uint32_t p0 = turn(std::fmod(_colour + _fsc * k0, 1.0)), step = turn(_fsc);
  smooth<kColour>(u, m, colour, _f.data());
  for (int k = 0; k < m; k++)
    v[k0 + k] += _f[k] * _wave[(p0 + static_cast<uint32_t>(k) * step) >> 20].imag();
  smooth<kColour>(w, m, colour, _f.data());
  const float sign = v_minus ? -1.f : 1.f;
  for (int k = 0; k < m; k++)
    v[k0 + k] += sign * _f[k] * _wave[(p0 + static_cast<uint32_t>(k) * step) >> 20].real();
}

void Transmitter::make(size_t n, double offset_hz, std::array<float, 2> cn_db, uint8_t *words) {
  static const std::array<float, kSide> h = half_band();
  _video.erase(_video.begin(), _video.begin() + static_cast<std::ptrdiff_t>(_sent)), _sent = 0;
  while (_video.size() < n + 3)
    line();
  _sent = n;
  // The carrier at 40 MS/s, turned by the video (between two of its samples: by the four around), so that what lies beyond the
  // stream's 20 MHz does not fold back into it. Every other sample in _rf[0], [1] (I, Q), those between in [2], [3]
  for (std::vector<float> &r : _rf)
    std::copy(r.end() - kPast, r.end(), r.begin()), r.resize(kPast + n);
  const bool heard = std::abs(offset_hz) < 18e6; // (else it is out of the stream)
  if (heard) {
    const float hz = static_cast<float>(4294967296.0 / (2 * kFs)); // turns of 2^32 a sample
    const float mean = (static_cast<float>(offset_hz) - kMiddle * kSyncHz) * hz, swing = kSyncHz * hz;
    float *r[4];
    for (int i = 0; i < 4; i++)
      r[i] = _rf[i].data() + kPast;
    for (size_t at = 0; at < n; at += kSpan) {
      const int m = static_cast<int>(std::min<size_t>(kSpan, n - at));
      const float *v = _video.data() + at;
      int32_t on[2][kSpan];
      for (int k = 0; k < m; k++) {
        on[0][k] = static_cast<int32_t>(mean + swing * v[k + 1]);
        on[1][k] = static_cast<int32_t>(mean + swing * (0.5625f * (v[k + 1] + v[k + 2]) - 0.0625f * (v[k] + v[k + 3])));
      }
      for (int k = 0; k < m; k++) {
        const std::complex<float> x = _wave[(_phase += static_cast<uint32_t>(on[0][k])) >> 20], y = _wave[(_phase += static_cast<uint32_t>(on[1][k])) >> 20];
        r[0][at + k] = x.real(), r[1][at + k] = x.imag(), r[2][at + k] = y.real(), r[3][at + k] = y.imag();
      }
    }
  } else {
    for (std::vector<float> &r : _rf)
      std::fill(r.begin(), r.end(), 0.f);
  }

  // Each antenna: the signal, B's turned by the way it is further, and noise of its own
  struct Path {
    float re, im, noise;
  } path[2];
  for (int p = 0; p < 2; p++) {
    const float cn = std::pow(10.f, std::clamp(cn_db[p], -60.f, 60.f) / 10), a = kRms * std::sqrt(cn / (1 + cn));
    path[p] = {a * (p ? 0.45f : 1), a * (p ? 0.893f : 0), kRms * std::sqrt(1 / (1 + cn))};
  }
  for (size_t at = 0; at < n; at += kSpan) {
    const std::complex<float> *noise[2];
    for (auto &x : noise) {
      _dice ^= _dice << 13, _dice ^= _dice >> 7, _dice ^= _dice << 17;
      x = _noise.data() + (_dice >> 20) % kNoise;
    }
    const int m = static_cast<int>(std::min<size_t>(kSpan, n - at));
    alignas(64) float out[4][kSpan];
    alignas(64) float sr[kSpan], si[kSpan];
    const float *r = _rf[0].data() + at, *i = _rf[1].data() + at, *rm = _rf[2].data() + at + kSide - 1, *im = _rf[3].data() + at + kSide - 1;
    for (int k = 0; k < m; k++) {
      float x = 0.5f * rm[k], y = 0.5f * im[k];
      for (int t = 0; t < kSide; t++)
        x += h[t] * (r[k + kSide + t] + r[k + kSide - 1 - t]), y += h[t] * (i[k + kSide + t] + i[k + kSide - 1 - t]);
      sr[k] = x, si[k] = y;
    }
    for (int p = 0; p < 2; p++) {
      const Path q = path[p];
      const float *w = reinterpret_cast<const float *>(noise[p]);
      for (int k = 0; k < m; k++) {
        out[2 * p][k] = q.re * sr[k] - q.im * si[k] + q.noise * w[2 * k];
        out[2 * p + 1][k] = q.re * si[k] + q.im * sr[k] + q.noise * w[2 * k + 1];
      }
    }
    uint32_t bits[4][kSpan];
    for (int c = 0; c < 4; c++)
      for (int k = 0; k < m; k++)
        bits[c][k] = static_cast<uint32_t>(static_cast<int32_t>(std::clamp(out[c][k], -2047.f, 2047.f) + 2048.5f) - 2048) & 0xfff;
    uint32_t *to = reinterpret_cast<uint32_t *>(words + 8 * at);
    for (int k = 0; k < m; k++) // (12 bits each: A's I and Q, B's I and Q)
      to[2 * k] = bits[0][k] | bits[1][k] << 12 | bits[2][k] << 24, to[2 * k + 1] = bits[2][k] >> 8 | bits[3][k] << 4;
  }
}

} // namespace sim
