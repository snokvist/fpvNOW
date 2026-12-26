// SPDX-License-Identifier: GPL-2.0-only
// Where the OSD's shader runs (osd::boxes): every pixel the painter draws is in a box, a pixel or more from its edge; no box
// lies over another; and with the figures fpvNOW shows they are a small part of the screen.
#include "../src/osd.h"

#include <cstdio>
#include <random>
#include <vector>

using namespace fpv;

static int failed = 0;
#define CHECK(x) ((x) ? void() : void((failed++, std::printf("%s:%d: %s\n", __FILE__, __LINE__, #x))))

// The boxes' share of the screen
static double look(const hdz::Osd &g) {
  constexpr int W = kp::OsdPainter::kScreenW, H = kp::OsdPainter::kScreenH;
  std::vector<uint8_t> px(size_t(W) * H * 4), in(size_t(W) * H);
  for (int r = 0; r < g.rows; r++)
    osd::painter().draw_row(g, r, px.data());
  size_t area = 0, twice = 0, out = 0, drawn = 0;
  for (const osd::Box &b : osd::boxes(g))
    for (int y = std::max(0, b.y0); y < std::min(H, b.y1); y++)
      for (int x = std::max(0, b.x0); x < std::min(W, b.x1); x++) {
        uint8_t &v = in[size_t(y) * W + x];
        twice += v != 0, area++;
        v = x == b.x0 || x == b.x1 - 1 || y == b.y0 || y == b.y1 - 1 ? 1 : 2; // (1: the edge)
      }
  for (size_t i = 0; i < in.size(); i++)
    if (px[i * 4 + 3])
      drawn++, out += in[i] != 2;
  CHECK(twice == 0);
  CHECK(out == 0);
  bool any = false;
  for (int r = 0; r < g.rows; r++)
    for (int c = 0; c < g.cols; c++)
      any |= g.cell[r][c] != 0;
  CHECK(any == !osd::boxes(g).empty() && (drawn == 0 || any));
  return static_cast<double>(area) / (W * H);
}

int main() {
  hdz::Osd g;
  CHECK(osd::boxes(g).empty()); // (no grid yet)
  g.cols = 50, g.rows = 18;
  CHECK(look(g) == 0);

  Overlay ov;
  ov.left = {{"R8"}, {"5917 MHz"}, {"PAL"}, {"Latency  4.7 ms"}};
  ov.right = {{"RX1 24 dB"}, {"Lock 100%"}, {"Gain auto 15 dB"}};
  ov.osd = {{"ELRS 250 Hz"}, {"LQ  99%  -45 dBm"}, {"16.4V 80%"}, {"ACRO"}, {"Armed", 1}};
  const double share = look(osd::grid(ov, 0));
  std::printf("the usual figures: %.0f %% of the screen\n", 100 * share);
  CHECK(share > 0 && share < 0.25);

  // Figures as long as they get, in the same rows from both sides: they meet in the middle
  ov.left = ov.right = {{std::string(40, 'W')}, {std::string(25, 'M')}};
  look(osd::grid(ov, 0));

  std::mt19937 rng(1);
  for (const auto &[cols, rows] : {std::pair(50, 18), std::pair(53, 20)}) // (the goggles' two)
    for (int n = 0; n < 60; n++) {
      hdz::Osd h;
      h.cols = cols, h.rows = rows;
      for (int k = rng() % (n < 40 ? 12 : 400); k > 0; k--)
        h.cell[rng() % rows][rng() % cols] = static_cast<uint16_t>(1 + rng() % 511);
      look(h);
    }
  std::printf("%s\n", failed ? "FAILED" : "ok");
  return failed != 0;
}
