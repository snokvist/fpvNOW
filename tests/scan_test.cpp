// SPDX-License-Identifier: GPL-2.0-only
// The scan (src/scan.h) of a card that gives 20 MS/s: every channel is looked at where a picture is watched from, and noise is no video.
#include <cmath>
#include <cstdio>
#include <random>

#include <fpvdroid/analog.h>

#include "../src/scan.h"

int main() {
  int failed = 0;
  const auto check = [&](bool ok, const char *what) { failed += !ok, ok ? 0 : std::printf("FAIL %s\n", what); };
  const std::vector<double> plan = fpv::Scanner::channel_plan();
  for (const kp::FpvChannel &c : kp::fpv_channels()) {
    bool in = false;
    for (const double hz : plan)
      in |= std::abs(c.mhz * 1e6 - hz) >= 2.5e6 && std::abs(c.mhz * 1e6 - hz) <= 7e6;
    check(in, c.name);
  }
  for (const double hz : plan)
    check(std::fmod(hz, 5e6) == 0, "a step off the chip's 5 MHz");
  fpv::Scanner s;
  s.start(fpv::Scanner::kSlowFs);
  std::mt19937 dice(1);
  std::normal_distribution<float> noise(0, 20);
  std::vector<std::complex<float>> bank(8192);
  int steps = 0;
  for (double hz = s.next(); hz > 0; hz = s.next(), steps++)
    for (uint64_t k = 0;; k++) {
      for (auto &x : bank)
        x = {noise(dice), noise(dice)};
      if (s.take(bank.data(), bank.size(), k, hz))
        break;
      if (k > 400)
        return std::printf("FAIL a step does not end\n"), 1;
    }
  check(steps == static_cast<int>(plan.size()) && steps == s.steps() && s.found().empty(), "noise");
  return failed ? 1 : 0;
}
