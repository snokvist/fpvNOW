// SPDX-License-Identifier: GPL-2.0-only
// A tone from a camera whose clock for its sound is off: it goes on without a break, and keeps to its times (src/sound_pace.h).
#include <cstdio>

#include "../src/sound_pace.h"

int main() {
  int fail = 0;
  for (const double off : {-0.0095, -0.0075, 0., 0.000077, 0.0075, 0.0095}) {
    fpv::SoundPace pace;
    std::vector<int16_t> all;
    double most = 0, begun = 0, next = 0;
    bool whole = true;
    for (int i = 0; i < 3000; i++) { // a minute; the times come uneven by 1 ms
      std::vector<int16_t> in(960);
      for (size_t k = 0; k < in.size(); k++)
        in[k] = static_cast<int16_t>(std::lround(10000 * std::sin(2 * M_PI * 440 / 48000 * static_cast<double>(static_cast<size_t>(i) * 960 + k))));
      const double due = 5 + 0.02 * (1 + off) * i + 0.0005 * (i * 7 % 3 - 1);
      double at = due;
      const std::vector<int16_t> o = pace.run(in.data(), in.size(), at);
      whole &= i == 0 || std::abs(at - next) < 1e-9;
      next = at + static_cast<double>(o.size()) / 48000, begun = i ? begun : at;
      if (i > 100)
        most = std::max(most, std::abs(at - due));
      all.insert(all.end(), o.begin(), o.end());
    }
    // A break is a corner in the tone: what is left of it after the filter that takes a tone of about 440 Hz away
    const double w = 2 * std::cos(2 * M_PI * 440 / 48000);
    double corner = 0;
    for (size_t k = 100; k + 2 < all.size(); k++)
      corner = std::max(corner, std::abs(all[k] - w * all[k + 1] + all[k + 2]));
    const bool ok = whole && most < 0.006 && corner < 8;
    std::printf("%s clock off by %+.4f %%: at most %.1f ms off, the sharpest corner %.1f of 10000\n", ok ? "ok  " : "FAIL", 100 * off, 1e3 * most, corner);
    fail += !ok;
  }
  // A real gap: it begins again at its time
  fpv::SoundPace pace;
  const std::vector<int16_t> in(960);
  double a = 1, a2 = 1.021, b = 1.5;
  pace.run(in.data(), in.size(), a);
  bool ok = pace.anew();
  pace.run(in.data(), in.size(), a2), ok &= !pace.anew();
  pace.run(in.data(), in.size(), b), ok &= pace.anew() && b == 1.5;
  std::printf("%s after a gap it begins at its time, and says so\n", ok ? "ok  " : "FAIL");
  return fail + !ok > 0;
}
