// SPDX-License-Identifier: GPL-2.0-only
// The propellers in the simulator's picture (sim/props.h): where they are, that they turn, and that they stop.
#include <cstdio>
#include <vector>

#include "../sim/props.h"

static int failed = 0;
#define CHECK(x) ((x) ? void() : void((failed++, std::printf("%s:%d: %s\n", __FILE__, __LINE__, #x))))

int main() {
  for (const int h : {576, 480}) {
    constexpr int w = 720;
    sim::Props p(w, h);
    const std::vector<uint8_t> grey(static_cast<size_t>(w * h) * 4, 170);
    const auto drawn = [&] { auto v = grey; p.draw(v.data()); return v; };
    const auto run = [&](float throttle, double s) { for (double t = 0; t < s; t += 0.02) p.step(0.02, throttle); };
    const auto still = drawn();
    p.step(0.02, -1);
    CHECK(p.speed() == 0 && drawn() == still);
    run(0, 1);
    const double idle = p.speed();
    const auto a = drawn();
    p.step(0.02, 0);
    CHECK(idle > 40 && idle < 70 && drawn() != a);
    run(1, 1);
    CHECK(p.speed() > 5 * idle);
    // at full throttle, a disc in each corner: no further in than the HUD's panels (35 %), in the lowest third; the middle and the sky are free
    const auto full = drawn();
    long in[2] = {}, out = 0, alpha = 0;
    for (int y = 0; y < h; y++)
      for (int x = 0; x < w; x++) {
        const size_t i = static_cast<size_t>(y * w + x) * 4;
        alpha += full[i + 3] != 170;
        if (full[i] == 170 && full[i + 1] == 170 && full[i + 2] == 170)
          continue;
        const bool corner = y > h * 2 / 3 && (x < w * 35 / 100 || x >= w * 65 / 100);
        corner ? in[x >= w / 2]++ : out++;
      }
    const long third = static_cast<long>(w / 3) * (h / 3);
    CHECK(out == 0 && alpha == 0 && in[0] > third / 2 && in[1] > third / 2);
    run(-1, 5);
    const auto end = drawn();
    p.step(0.02, -1);
    CHECK(p.speed() == 0 && drawn() == end);
  }
  std::printf(failed ? "FAILED\n" : "ok\n");
  return failed != 0;
}
