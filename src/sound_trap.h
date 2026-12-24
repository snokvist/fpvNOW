// SPDX-License-Identifier: GPL-2.0-only
// The video transmitter's sound carrier taken out of the picture. It lies 6.5 MHz above the video's (fm_sound.h) and is in
// the discriminator's output with it, a steady tone about a seventh of black to white high. The decoder keeps the finest
// detail of a clean signal, up to its pixels' own limit (6.7 MHz), and the tone with it: every plain area had fine upright
// stripes that swayed with the sound, and wider bands where the screen's pixels do not fall on the picture's.
// Two notches side by side, 80 kHz apart: 29 dB and more off the carrier with its sound's swing (+-50 kHz); of the
// picture, 0.1 dB at the colour (4.43 MHz), 0.4 at 5.5 MHz, 1.4 at 6.
#pragma once
#include <cmath>
#include <cstddef>

namespace fpv {

class SoundTrap {
public:
  SoundTrap() {
    constexpr double kFs = 20e6, kPi = 3.14159265358979323846;
    for (int i = 0; i < 2; i++) {
      const double c = std::cos(2 * kPi * (i ? 6.535e6 : 6.465e6) / kFs), r = 1 - kPi * 0.4e6 / kFs;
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
  void run(float *d, size_t n) {
    for (Notch &s : _s) {
      float x1 = s.x1, x2 = s.x2, y1 = s.y1, y2 = s.y2; // the two samples before, in and out
      size_t i = 0;
      for (; i + 4 <= n; i += 4) {
        const V x = {d[i], d[i + 1], d[i + 2], d[i + 3]}, xa = {x1, x[0], x[1], x[2]}, xb = {x2, x1, x[0], x[1]};
        const V w = s.g * (x + xb) + s.gb * xa;
        const V y = w[0] * s.h[0] + w[1] * s.h[1] + w[2] * s.h[2] + w[3] * s.h[3] + (y1 * s.p1 + y2 * s.p2);
        x1 = x[3], x2 = x[2], y1 = y[3], y2 = y[2];
        for (int k = 0; k < 4; k++) d[i + k] = y[k];
      }
      for (; i < n; i++) {
        const float x = d[i], y = s.g * (x + x2) + s.gb * x1 + s.p1[0] * y1 + s.p2[0] * y2;
        x2 = x1, x1 = x, y2 = y1, y1 = d[i] = y;
      }
      const bool fine = std::isfinite(x1 + x2 + y1 + y2);
      s.x1 = fine ? x1 : 0, s.x2 = fine ? x2 : 0, s.y1 = fine ? y1 : 0, s.y2 = fine ? y2 : 0;
    }
  }

private:
  typedef float V __attribute__((vector_size(16)));
  struct Notch {
    V h[4], p1, p2;
    float g, gb, x1 = 0, x2 = 0, y1 = 0, y2 = 0;
  } _s[2];
};

} // namespace fpv
