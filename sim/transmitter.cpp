// SPDX-License-Identifier: GPL-2.0-only
#include "transmitter.h"

#include <algorithm>
#include <cmath>
#include <cstring>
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
constexpr int kSpan = 256;          // samples worked on together, and of one place in the noise
constexpr size_t kNoise = 1 << 17;  // (0.5 MB: more would take the cache from the decoder)

// The two functions with nearly all of the work, twice on a PC: also for processors with AVX2 and FMA, chosen as the program starts
#if defined(__x86_64__) && !defined(__SANITIZE_THREAD__) // (which such a choice does not start under)
#define FAST __attribute__((target_clones("default", "arch=x86-64-v3")))
#else
#define FAST
#endif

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

// Cosine and sine of a turn of 2^32, to 7e-6: both by how far it is from a quarter turn up or down
[[gnu::always_inline]] inline void turn(int32_t at, float &co, float &si) {
  const float x = static_cast<float>(at) * 0x1p-31f, h = std::abs(x) - 0.5f, q = h * h;
  co = -h * (3.141582f + q * (-5.167143f + q * (2.541899f + q * -0.5546361f)));
  si = std::copysign(0.9999933f + q * (-4.933938f + q * (4.041284f + q * -1.222127f)), x);
}

// A symmetric low-pass over a line, v to out; v has N / 2 more on either side
template <int N> [[gnu::always_inline]] inline void smooth(const float *v, int n, const std::array<float, N> &h, float *__restrict out) {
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
    : _pal(s == Standard::Pal), _line_n(_pal ? 64 * kPerUs : 227.5 * kFs / kNtscFsc), _fsc((_pal ? kPalFsc : kNtscFsc) / kFs), _next(std::move(next)), _noise(kNoise + 2 * kSpan) {
  for (std::vector<float> &r : _rf)
    r.resize(kPast + kSpan);
  for (int k = 0; k < static_cast<int>(_line_n) + 2; k++) // (a line of the colour carrier)
    _sin.push_back(static_cast<float>(std::sin(kTau * _fsc * k))), _cos.push_back(static_cast<float>(std::cos(kTau * _fsc * k)));
  std::mt19937 r(1);
  std::normal_distribution<float> g(0, std::numbers::sqrt2_v<float> / 2); // (its power: 1)
  for (float &x : _noise)
    x = g(r);
}

void Transmitter::pulse(float *v, int n, double from, double to) {
  constexpr double kEdge = 0.25; // (us, from end to end)
  const int a = std::max(0, static_cast<int>((from - kEdge) * kPerUs)), b = std::min(n, static_cast<int>((to + kEdge) * kPerUs) + 2);
  for (int k = a; k < b; k++) {
    const double t = (k + _start) / kPerUs, in = std::min(t - from, to - t); // (how far inside of its nearer edge)
    if (in > -kEdge / 2)
      v[k] -= in >= kEdge / 2 ? 1.f : static_cast<float>(0.5 + 0.5 * std::sin(std::numbers::pi * in / kEdge));
  }
}

// The frame in half lines, from the first broad pulse of the field that begins with a line: that field's 312 (NTSC 262)
// lines, and the other's one more, whose first broad pulse is half way through its line 0. So the other's lines are half
// a line higher: the upper ones, the picture's even rows
void Transmitter::line() {
  const int halves = _pal ? 625 : 525, few = _pal ? 5 : 6, first = _pal ? 22 : 18, rows = _pal ? 288 : 242;
  const int second = (halves - 1) / 2; // (the other field's line 0)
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
    const std::complex<float> c = std::complex<float>{w, -u} * std::polar(1.f, static_cast<float>(kTau * _colour));
    for (int k = static_cast<int>(from * kPerUs); k < static_cast<int>(to * kPerUs); k++)
      v[k] += c.real() * _cos[k] - c.imag() * _sin[k];
    const bool upper = _line >= second;
    const int row = _line - (upper ? second : 0) - first;
    if (row == 0) // (as late as can be)
      _image = _next();
    if (row >= 0 && row < rows && _image.px)
      picture(v, n, std::min(_image.height - 1, (4 * row + (upper ? 1 : 3)) * _image.height / (4 * rows)));
  }
  _start = _start + n - _line_n;
  _colour = std::fmod(_colour + _fsc * n, 1.0);
  _v_minus = _pal && !_v_minus;
  _line = (_line + 1) % halves;
}

// (BT.601's line: 720 samples of 13.5 MHz, as many after the sync as the decoder has them: its video_std.h)
FAST void Transmitter::picture(float *v, int n, int row) {
  const Image &im = _image;
  constexpr int kLuma = 11, kColour = 13, kPad = 8;
  static const auto luma = low_pass<kLuma>(5.2e6, 3.2);
  static const auto colour = low_pass<kColour>(0, 2.04); // (1.3 MHz)
  const float white = _pal ? 700.f / 300 : 100.f / 40;
  const double from = (_pal ? 132 : 122) / 13.5 * kPerUs, wide = 720 / 13.5 * kPerUs;
  const int k0 = static_cast<int>(from), m = std::min(static_cast<int>(wide) + 2, n - k0);
  // The row's Y, U and V, then each between its two nearest pixels
  const uint8_t *px = im.px + static_cast<size_t>(row) * static_cast<size_t>(im.width) * 4;
  _row.resize(static_cast<size_t>(im.width + 8) * 3);
  float *ry = _row.data(), *ru = ry + im.width + 8, *rv = ru + im.width + 8;
  for (int i = 0; i < im.width; i++) {
    const float r = px[4 * i] * (white / 255), g = px[4 * i + 1] * (white / 255), b = px[4 * i + 2] * (white / 255), y = 0.299f * r + 0.587f * g + 0.114f * b;
    ry[i] = y, ru[i] = 0.493f * (b - y), rv[i] = 0.877f * (r - y);
  }
  for (auto *x : {&_y, &_u, &_v})
    x->resize(static_cast<size_t>(m + 2 * kPad + 8)), std::fill_n(x->begin(), kPad + 2, 0.f), std::fill(x->end() - kPad - 4, x->end(), 0.f);
  _f.resize(static_cast<size_t>(m)), _g.resize(static_cast<size_t>(m));
  float *y = _y.data() + kPad, *u = _u.data() + kPad, *w = _v.data() + kPad;
  const float a = static_cast<float>((k0 + _start - from) / wide * im.width) - 0.5f, by = static_cast<float>(im.width / wide), end = static_cast<float>(im.width) - 0.5f;
  for (float *x : {ry, ru, rv})
    std::fill_n(x + im.width, 8, x[im.width - 1]);
  typedef float F8 __attribute__((vector_size(32)));
  typedef int I8 __attribute__((vector_size(32)));
  const int first = std::max(0, static_cast<int>(std::ceil((-0.5f - a) / by))), last = std::min(m, static_cast<int>(std::ceil((end - a) / by)));
  int k = first;
  for (; by > 1 && k < last; k++) { // (more pixels than samples: the eight's would not lie in one vector)
    const float x = std::clamp(a + by * static_cast<float>(k), 0.f, static_cast<float>(im.width - 1));
    const int i = static_cast<int>(x);
    const float f = x - static_cast<float>(i);
    y[k] = ry[i] + f * (ry[i + 1] - ry[i]), u[k] = ru[i] + f * (ru[i + 1] - ru[i]), w[k] = rv[i] + f * (rv[i + 1] - rv[i]);
  }
  for (; k < last; k += 8) {
    const int i0 = static_cast<int>(std::max(0.f, a + by * static_cast<float>(k)));
    F8 f; I8 at;
    for (int j = 0; j < 8; j++) {
      const float x = std::clamp(a + by * static_cast<float>(k + j), 0.f, static_cast<float>(im.width - 1));
      const int i = static_cast<int>(x);
      f[j] = x - static_cast<float>(i), at[j] = i - i0;
    }
    const auto get = [&](const float *from, float *to) {
      F8 p, q;
      std::memcpy(&p, from + i0, sizeof p), std::memcpy(&q, from + i0 + 1, sizeof q);
      p = __builtin_shuffle(p, at), q = __builtin_shuffle(q, at);
      p += f * (q - p);
      std::memcpy(to + k, &p, sizeof p);
    };
    get(ry, y), get(ru, u), get(rv, w);
  }
  for (float *x : {y, u, w})
    std::fill(x + last, x + m + kPad, 0.f);
  smooth<kLuma>(y, m, luma, _f.data());
  for (int k = 0; k < m; k++)
    v[k0 + k] += _f[k];
  // Both on the colour carrier: u sin + w cos of (what it has turned by at the line's start, and since)
  smooth<kColour>(u, m, colour, _f.data());
  smooth<kColour>(w, m, colour, _g.data());
  const float turned = static_cast<float>(kTau * _colour), si = std::sin(turned), co = std::cos(turned), sign = _v_minus ? -1.f : 1.f;
  for (int k = 0; k < m; k++) {
    const float a = _f[k], b = sign * _g[k];
    v[k0 + k] += (a * co - b * si) * _sin[k0 + k] + (a * si + b * co) * _cos[k0 + k];
  }
}

FAST void Transmitter::make(size_t n, double offset_hz, std::array<float, 2> cn_db, uint8_t *words) {
  static const std::array<float, kSide> h = half_band();
  _video.erase(_video.begin(), _video.begin() + static_cast<std::ptrdiff_t>(_sent)), _sent = 0;
  while (_video.size() < n + 3)
    line();
  _sent = n;
  const bool heard = std::abs(offset_hz) < 18e6; // (else it is out of the stream)
  const float hz = static_cast<float>(4294967296.0 / (2 * kFs)); // turns of 2^32 a sample
  const float mean = (static_cast<float>(offset_hz) - kMiddle * kSyncHz) * hz, swing = kSyncHz * hz;

  // Each antenna: the signal, B's turned by the way it is further, and noise of its own
  struct Path {
    float re, im, noise;
  } path[2];
  for (int p = 0; p < 2; p++) {
    const float cn = std::pow(10.f, std::clamp(cn_db[p], -60.f, 60.f) / 10), a = heard ? kRms * std::sqrt(cn / (1 + cn)) : 0;
    path[p] = {a * (p ? 0.45f : 1), a * (p ? 0.893f : 0), kRms * std::sqrt(1 / (1 + cn))};
  }
  uint32_t phase = _phase; // (here: each one waits for the one before)
  for (size_t at = 0; at < n; at += kSpan) { // (so few at a time that all of it stays in the processor's nearest memory)
    const int m = static_cast<int>(std::min<size_t>(kSpan, n - at));
    // The carrier at 40 MS/s, turned by the video (between two of its samples: by the four around), so that what lies beyond the
    // stream's 20 MHz does not fold back into it. Every other sample in _rf[0], [1] (I, Q), those between in [2], [3]
    const float *v = _video.data() + at;
    int32_t on[2][kSpan];
    for (int k = 0; k < m; k++) {
      on[0][k] = static_cast<int32_t>(mean + swing * v[k + 1]);
      on[1][k] = static_cast<int32_t>(mean + swing * (0.5625f * (v[k + 1] + v[k + 2]) - 0.0625f * (v[k] + v[k + 3])));
    }
    for (int k = 0; k < m; k++) // (from how far it turns to where it is)
      on[0][k] = static_cast<int32_t>(phase += static_cast<uint32_t>(on[0][k])), on[1][k] = static_cast<int32_t>(phase += static_cast<uint32_t>(on[1][k]));
    for (int i = 0; i < 2; i++) {
      float *co = _rf[2 * i].data(), *si = _rf[2 * i + 1].data();
      std::copy_n(co + _had, kPast, co), std::copy_n(si + _had, kPast, si);
      for (int k = 0; k < m; k++)
        turn(on[i][k], co[kPast + k], si[kPast + k]);
    }
    const float *noise[2];
    for (auto &x : noise) {
      _dice ^= _dice << 13, _dice ^= _dice >> 7, _dice ^= _dice << 17;
      x = _noise.data() + (_dice >> 20) % kNoise;
    }
    alignas(64) float out[4][kSpan];
    alignas(64) float sr[kSpan], si[kSpan];
    const float *r = _rf[0].data(), *i = _rf[1].data(), *rm = _rf[2].data() + kSide - 1, *im = _rf[3].data() + kSide - 1;
    for (int k = 0; k < m; k++) {
      float x = 0.5f * rm[k], y = 0.5f * im[k];
      for (int t = 0; t < kSide; t++)
        x += h[t] * (r[k + kSide + t] + r[k + kSide - 1 - t]), y += h[t] * (i[k + kSide + t] + i[k + kSide - 1 - t]);
      sr[k] = x, si[k] = y;
    }
    for (int p = 0; p < 2; p++) {
      const Path q = path[p];
      const float *w = noise[p];
      for (int k = 0; k < m; k++) {
        out[2 * p][k] = q.re * sr[k] - q.im * si[k] + q.noise * w[k];
        out[2 * p + 1][k] = q.re * si[k] + q.im * sr[k] + q.noise * w[kSpan + k];
      }
    }
    uint32_t bits[4][kSpan];
    for (int c = 0; c < 4; c++)
      for (int k = 0; k < m; k++)
        bits[c][k] = static_cast<uint32_t>(static_cast<int32_t>(std::clamp(out[c][k], -2047.f, 2047.f) + 2048.5f) - 2048) & 0xfff;
    uint32_t *to = reinterpret_cast<uint32_t *>(words + 8 * at);
    for (int k = 0; k < m; k++) // (12 bits each: A's I and Q, B's I and Q)
      to[2 * k] = bits[0][k] | bits[1][k] << 12 | bits[2][k] << 24, to[2 * k + 1] = bits[2][k] >> 8 | bits[3][k] << 4;
    _had = m;
  }
  _phase = phase;
}

} // namespace sim
