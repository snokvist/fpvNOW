// SPDX-License-Identifier: GPL-2.0-only
// SoundTrap: the sound carrier goes, with its swing; the picture's band, its colour and its levels stay; the same in any blocks.
#include <cmath>
#include <cstdio>
#include <vector>

#include "../src/sound_trap.h"

namespace {

int bad = 0;
void check(bool ok, const char *what, double v) {
  std::printf("%s %s: %.3f\n", ok ? "ok  " : "FAIL", what, v);
  bad += !ok;
}

// A tone of hz (and an amplitude of 1) through the trap: what is left of it (dB), once it has settled
double left_of(double hz, double carrier = 6.5e6) {
  std::vector<float> d(40000);
  for (size_t i = 0; i < d.size(); i++) d[i] = static_cast<float>(std::sin(2 * M_PI * std::fmod(hz / 20e6 * static_cast<double>(i), 1.0)));
  fpv::SoundTrap t;
  t.tune(carrier);
  t.run(d.data(), d.size());
  double p = 0;
  for (size_t i = 20000; i < d.size(); i++) p += d[i] * d[i];
  return 10 * std::log10(p / 20000 * 2 + 1e-12);
}

} // namespace

int main() {
  for (double hz : {6.45e6, 6.5e6, 6.55e6}) check(left_of(hz) < -28, "the sound's carrier, dB", left_of(hz));
  for (double hz : {0.5e6, 3e6, 4.43e6, 5e6}) check(std::fabs(left_of(hz)) < 0.25, "the picture, dB", left_of(hz));
  check(left_of(5.5e6) > -0.6, "its finest detail (5.5 MHz), dB", left_of(5.5e6));
  // a transmitter with its sound at 6.0 MHz
  for (double hz : {5.95e6, 6.0e6, 6.05e6}) check(left_of(hz, 6.0e6) < -28, "the carrier at 6.0 MHz, dB", left_of(hz, 6.0e6));
  for (double hz : {0.5e6, 3e6, 4.43e6, 5e6}) check(std::fabs(left_of(hz, 6.0e6)) < 0.5, "... the picture, dB", left_of(hz, 6.0e6));
  check(left_of(5.5e6, 6.0e6) > -2, "... its finest detail (5.5 MHz), dB", left_of(5.5e6, 6.0e6));
  {
    std::vector<float> flat(4000, 2);
    fpv::SoundTrap t;
    t.run(flat.data(), 2000), t.tune(6.0e6), t.run(flat.data() + 2000, 2000);
    double off = 0;
    for (size_t i = 1000; i < flat.size(); i++) off = std::max<double>(off, std::fabs(flat[i] - 2));
    check(off < 0.1, "changed over on the way: how far the level strays", off);
  }
  // a level step (sync to white, over 0.2 us: about what the picture's band has room for): its levels exact, and soon
  std::vector<float> d(4000, -2.9f), a, b;
  for (size_t i = 2000; i < d.size(); i++) d[i] = i < 2004 ? 0.25f - 3.15f * std::cos(static_cast<float>(M_PI) * static_cast<float>(i - 1999) / 5) : 3.4f;
  a = b = d;
  fpv::SoundTrap one, two;
  one.run(a.data(), a.size());
  for (size_t i = 0; i < b.size(); i += 37) two.run(b.data() + i, std::min<size_t>(37, b.size() - i));
  check(std::fabs(a[1999] + 2.9f) < 1e-3, "the level before a step", a[1999]);
  double ring = 0, late = 0, apart = 0;
  for (size_t i = 2006; i < 2040; i++) ring = std::max<double>(ring, std::fabs(a[i] - 3.4f) / 6.3);
  for (size_t i = 2040; i < 4000; i++) late = std::max<double>(late, std::fabs(a[i] - 3.4f) / 6.3);
  for (size_t i = 0; i < a.size(); i++) apart = std::max<double>(apart, std::fabs(a[i] - b[i]));
  check(ring < 0.03, "how far it rings from 0.3 us after it, of the step", ring);
  check(late < 0.006, "... and from 2 us", late);
  check(apart < 1e-4, "the same in any blocks, to", apart);
  // nothing it is given keeps it from going on
  float nan = NAN;
  one.run(&nan, 1);
  one.run(d.data(), d.size());
  check(std::isfinite(d.back()), "goes on after a NaN", d.back());
  return bad != 0;
}
