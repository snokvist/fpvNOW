// SPDX-License-Identifier: GPL-2.0-only
#include "osd.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

// The font, built in (CMakeLists.txt: FPVNOW_OSD_FONT, the BMP's path)
asm(".section .rodata\n"
    ".balign 4\n"
    "fpvnow_osd_font:\n"
    ".incbin \"" FPVNOW_OSD_FONT "\"\n"
    "fpvnow_osd_font_end:\n"
    ".previous\n");
extern "C" const unsigned char fpvnow_osd_font[], fpvnow_osd_font_end[];

namespace fpv::osd {
namespace {

constexpr int kCols = 50, kRows = 18;

// A 24-bit BMP (the font's form) as 0xAARRGGBB pixels, top row first; false: not one
bool read_bmp(const unsigned char *b, size_t n, std::vector<uint32_t> &px, int &w, int &h) {
  const auto u16 = [&](size_t at) { return static_cast<uint32_t>(b[at] | b[at + 1] << 8); };
  const auto u32 = [&](size_t at) { return u16(at) | u16(at + 2) << 16; };
  if (n < 54 || b[0] != 'B' || b[1] != 'M' || u16(28) != 24 || u32(30) != 0)
    return false;
  const size_t off = u32(10);
  w = static_cast<int32_t>(u32(18));
  const int32_t hh = static_cast<int32_t>(u32(22));
  h = std::abs(hh);
  const size_t stride = (static_cast<size_t>(w) * 3 + 3) & ~size_t(3);
  if (w <= 0 || h <= 0 || off + stride * h > n)
    return false;
  px.resize(static_cast<size_t>(w) * h);
  for (int y = 0; y < h; y++) {
    const unsigned char *row = b + off + stride * static_cast<size_t>(hh > 0 ? h - 1 - y : y); // (positive: bottom up)
    for (int x = 0; x < w; x++)
      px[static_cast<size_t>(y) * w + x] = 0xff000000u | row[x * 3 + 2] << 16 | row[x * 3 + 1] << 8 | row[x * 3];
  }
  return true;
}

// A figure's text as the font's codes: ASCII as it is, small letters as capitals, Betaflight's symbols (osd.h) as they
// are; any other character a space
std::vector<uint16_t> codes(const std::string &s) {
  std::vector<uint16_t> out;
  for (size_t i = 0; i < s.size(); i++) {
    const auto c = static_cast<unsigned char>(s[i]);
    if (c >= 0xc0) { // (a UTF-8 character of more than one byte)
      while (i + 1 < s.size() && (static_cast<unsigned char>(s[i + 1]) & 0xc0) == 0x80)
        i++;
      out.push_back(' ');
    } else if (c >= 'a' && c <= 'z') {
      out.push_back(static_cast<uint16_t>(c - 'a' + 'A'));
    } else if ((c >= 0x20 && c < 0x60) || c == 0x01 || c == 0x06 || c == 0x7b || (c >= 0x90 && c <= 0x97)) {
      out.push_back(c);
    } else {
      out.push_back(' ');
    }
  }
  return out;
}

} // namespace

std::string battery(int percent) {
  if (percent <= 0)
    return "\x97";
  return std::string(1, static_cast<char>(0x90 + std::clamp((100 - percent) / 15, 0, 6)));
}

hdz::Osd grid(const Overlay &ov, double t) {
  hdz::Osd g;
  g.cols = kCols, g.rows = kRows;
  const bool blink_off = std::fmod(t, 1.0) >= 0.5;
  // a column of figures: from row `row` down (down) or up to it, against column `col` (right: their last character)
  const auto column = [&](const std::vector<Figure> &figs, int row, bool down, int col, bool right) {
    for (size_t i = 0; i < figs.size(); i++) {
      const int r = down ? row + static_cast<int>(i) : row - static_cast<int>(figs.size() - 1 - i);
      if (r < 0 || r >= kRows || (figs[i].level == 2 && blink_off))
        continue;
      std::vector<uint16_t> c = codes(figs[i].text);
      c.resize(std::min<size_t>(c.size(), kCols / 2));
      const int x0 = right ? col + 1 - static_cast<int>(c.size()) : col;
      for (size_t k = 0; k < c.size(); k++)
        if (c[k] != ' ')
          g.cell[r][x0 + static_cast<int>(k)] = c[k];
    }
  };
  column(ov.left, kRows - 1, false, 1, false);
  column(ov.right, kRows - 1, false, kCols - 2, true);
  column(ov.osd, 0, true, kCols - 2, true);
  return g;
}

const kp::OsdPainter &painter() {
  static const kp::OsdPainter *p = [] {
    auto *q = new kp::OsdPainter;
    std::vector<uint32_t> px;
    int w = 0, h = 0;
    if (!read_bmp(fpvnow_osd_font, static_cast<size_t>(fpvnow_osd_font_end - fpvnow_osd_font), px, w, h) ||
        !q->set_font(px.data(), w, h))
      std::fprintf(stderr, "osd: the built-in font does not read\n");
    return q;
  }();
  return *p;
}

} // namespace fpv::osd
