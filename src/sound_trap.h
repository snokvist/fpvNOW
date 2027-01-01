// SPDX-License-Identifier: GPL-2.0-only
// The video transmitter's sound carrier taken out of the picture. It lies 6.5 MHz above the video's, or 6.0 (fm_sound.h),
// and is in the discriminator's output with it, a steady tone about a seventh of black to white high. The decoder keeps the finest
// detail of a clean signal, up to its pixels' own limit (6.7 MHz), and the tone with it: every plain area had fine upright
// stripes that swayed with the sound, and wider bands where the screen's pixels do not fall on the picture's.
// Two notches side by side, 80 kHz apart: 29 dB and more off the carrier with its sound's swing (+-50 kHz); of the
// picture, 0.1 dB at the colour (4.43 MHz), 0.4 at 5.5 MHz, 1.4 at 6. At 6.0 it costs more of the finest detail: 1.4 dB at 5.5.
#pragma once
#include <cmath>
#include <cstddef>
#include <cstring>

namespace fpv {

class SoundTrap {
public:
  SoundTrap() { tune(6.5e6); }
  // The carrier to take out (Hz); between two blocks, at any time: what it had of the signal it keeps
  void tune(double carrier) {
    if (carrier == _carrier)
      return;
    _carrier = carrier;
    constexpr double kFs = 20e6, kPi = 3.14159265358979323846;
    for (int i = 0; i < 2; i++) {
      const double c = std::cos(2 * kPi * (carrier + (i ? 35e3 : -35e3)) / kFs), r = 1 - kPi * 0.4e6 / kFs;
      const double g = (1 - 2 * r * c + r * r) / (2 - 2 * c), a1 = -2 * r * c, a2 = r * r; // (g: 1 at 0 Hz: the levels stay)
      Notch &s = _s[i];
      s.g = static_cast<float>(g), s.gb = static_cast<float>(-2 * c * g);
      // four samples at a time: what each of them, and the two put out before them, comes to in the four
      const double h[4] = {1, -a1, a1 * a1 - a2, 2 * a1 * a2 - a1 * a1 * a1};
      for (int k = 0; k < 4; k++) {
        for (int j = 0; j < 4; j++) s.h[j][k] = static_cast<float>(k >= j ? h[k - j] : 0);
        s.p1[k] = static_cast<float>(-a1 * h[k] - (k ? a2 * h[k - 1] : 0)), s.p2[k] = static_cast<float>(-a2 * h[k]);
      }
    }
  }
  // The discriminator's output, 20 MS/s, in place; it runs on from one block to the next
  void run(float *d, size_t n) { run(d, d, n); }
  // ... from d to o
  void run(const float *d, float *o, size_t n) {
    // Side by side: the second notch takes each four samples as soon as the first has them. (Each four hangs on the four
    // before by the feedback: one's wait is the other's time)
    // A long block in two halves at once, as each waits for its own feedback most of the time. The second half begins kWarm samples before its first
    // one, from nothing: of what it began with a hundred-millionth is left there
    constexpr size_t kWarm = 320;
    const size_t half = n / 8 * 4;
    V cx{}, cy{}, dx{}, dy{};
    const bool two = half >= 4 * kWarm;
    if (two)
      for (size_t i = half - kWarm; i < half; i += 4) {
        V x;
        std::memcpy(&x, d + i, sizeof x);
        cy = _s[0].four(x, cx, cy), cx = x;
        dy = _s[1].four(cy, dx, dy), dx = cy;
      }
    V ax = {0, 0, _s[0].x2, _s[0].x1}, ay = {0, 0, _s[0].y2, _s[0].y1}, bx = {0, 0, _s[1].x2, _s[1].x1}, by = {0, 0, _s[1].y2, _s[1].y1};
    size_t i = 0;
    if (two) {
      for (; i < half; i += 4) {
        V x, z;
        std::memcpy(&x, d + i, sizeof x), std::memcpy(&z, d + half + i, sizeof z);
        ay = _s[0].four(x, ax, ay), ax = x;
        cy = _s[0].four(z, cx, cy), cx = z;
        by = _s[1].four(ay, bx, by), bx = ay;
        dy = _s[1].four(cy, dx, dy), dx = cy;
        std::memcpy(o + i, &by, sizeof by), std::memcpy(o + half + i, &dy, sizeof dy);
      }
      ax = cx, ay = cy, bx = dx, by = dy, i = 2 * half;
    }
    for (; i + 4 <= n; i += 4) {
      V x;
      std::memcpy(&x, d + i, sizeof x);
      ay = _s[0].four(x, ax, ay), ax = x;
      by = _s[1].four(ay, bx, by), bx = ay;
      std::memcpy(o + i, &by, sizeof by);
    }
    _s[0].x1 = ax[3], _s[0].x2 = ax[2], _s[0].y1 = ay[3], _s[0].y2 = ay[2];
    _s[1].x1 = bx[3], _s[1].x2 = bx[2], _s[1].y1 = by[3], _s[1].y2 = by[2];
    for (Notch &s : _s) {
      for (size_t j = i; j < n; j++) o[j] = s.one(&s == _s ? d[j] : o[j]);
      if (!std::isfinite(s.x1 + s.x2 + s.y1 + s.y2)) s.x1 = s.x2 = s.y1 = s.y2 = 0;
    }
  }

private:
  typedef float V __attribute__((vector_size(16)));
  struct Notch {
    V h[4], p1, p2;
    float g, gb, x1 = 0, x2 = 0, y1 = 0, y2 = 0; // (the two samples before, in and out)
    V four(V x, V xb, V yb) const { // (xb, yb: the four before, in and out)
      const V x1 = __builtin_shufflevector(xb, x, 3, 4, 5, 6), x2 = __builtin_shufflevector(xb, x, 2, 3, 4, 5);
      const V w = g * (x + x2) + gb * x1;
      return w[0] * h[0] + w[1] * h[1] + w[2] * h[2] + w[3] * h[3] + (yb[3] * p1 + yb[2] * p2);
    }
    float one(float x) {
      const float y = g * (x + x2) + gb * x1 + p1[0] * y1 + p2[0] * y2;
      x2 = x1, x1 = x, y2 = y1, y1 = y;
      return y;
    }
  } _s[2];
  double _carrier = 0;
};

} // namespace fpv
