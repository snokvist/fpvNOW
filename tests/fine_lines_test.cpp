// SPDX-License-Identifier: GPL-2.0-only
// Fine lines (src/fine_lines.h) on frames made here: the picture's size, the field's own lines untouched for either
// parity, a slanted edge nearer to the truth than the lines' mean, a still picture whole, the same in strips as whole.
// 77 (skipped): no graphics without a window here.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

#include "../src/fine_lines.h"
#include "../tools/headless_gl.h"

namespace {

constexpr int kW = 720;
using Px = std::vector<uint8_t>;
int failed = 0;
void check(bool ok, const char *what) {
  std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
  failed += !ok;
}

// A bright half plane with a slanted, soft edge, moved by `shift`
Px scene(int h, double shift) {
  Px p(static_cast<size_t>(kW) * h * 4, 255);
  for (int y = 0; y < h; y++)
    for (int x = 0; x < kW; x++) {
      const double d = 0.35 * (x - 360 - shift) + (y - h / 2);
      const auto v = static_cast<uint8_t>(std::lround(40 + 170 / (1 + std::exp(-2 * d))));
      for (int c = 0; c < 3; c++) p[(static_cast<size_t>(y) * kW + x) * 4 + c] = v;
    }
  return p;
}
// A field of it, the lines between the mean of those either side
Px field(const Px &s, int h, bool upper) {
  Px p = s;
  const size_t row = kW * 4;
  for (int y = upper ? 1 : 0; y < h; y += 2)
    for (size_t i = 0; i < row; i++) p[y * row + i] = static_cast<uint8_t>((s[std::max(y - 1, upper ? 0 : 1) * row + i] + s[std::min(y + 1, upper ? h - 2 : h - 1) * row + i] + 1) / 2);
  return p;
}
Px read(GLuint tex, int h) {
  static GLuint fbo = 0;
  if (!fbo) glGenFramebuffers(1, &fbo);
  Px p(static_cast<size_t>(kW) * h * 4);
  glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
  glReadPixels(0, 0, kW, h, GL_RGBA, GL_UNSIGNED_BYTE, p.data());
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  return p;
}
double off(const Px &a, const Px &b, int h, int parity) { // rms over the lines of a parity, clear of the edges
  double s = 0, n = 0;
  for (int y = 20 + parity; y < h - 20; y += 2)
    for (int x = 20; x < kW - 20; x++, n++) {
      const size_t i = (static_cast<size_t>(y) * kW + x) * 4;
      s += (a[i] - b[i]) * (a[i] - b[i]);
    }
  return std::sqrt(s / n);
}

// As the window: the new lines into the texture, then Fine lines on it
struct Screen {
  fpv::FineLines fine;
  GLuint tex = 0;
  int h = 0;
  void put(const uint8_t *px, const float *q, int w, int hh, int y0, int y1, int done, uint64_t field, bool upper) {
    if (!tex) glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    if (h != hh) h = hh, glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, px);
    else glTexSubImage2D(GL_TEXTURE_2D, 0, 0, y0, w, y1 - y0, GL_RGBA, GL_UNSIGNED_BYTE, px + static_cast<size_t>(y0) * w * 4);
    fine.put(tex, px, q, w, h, y0, y1, done, field, upper);
  }
  GLuint texture() const { return tex; }
};

} // namespace

int main() {
  if (!fpv::headless_gl()) return std::puts("skipped: no OpenGL ES 3 without a window"), 77;
  for (const int h : {576, 484}) {
    const std::vector<float> q(h, 1e-4f);
    Screen whole, strips;
    double was = 0, is = 0, own = 0, apart = 0;
    for (int n = 0; n < 8; n++) { // moving: 6 pixels a field
      const bool upper = n % 2;
      const Px s = scene(h, 6 * n), f = field(s, h, upper);
      whole.put(f.data(), q.data(), kW, h, 0, h, h, n + 10, upper);
      for (int y = 0; y < h; y += 64) strips.put(f.data(), q.data(), kW, h, y, std::min(y + 64, h), std::min(y + 64, h), n + 10, upper);
      const Px a = read(whole.texture(), h), b = read(strips.texture(), h);
      own = std::max(own, off(a, s, h, upper ? 0 : 1));
      apart = std::max({apart, off(a, b, h, 0), off(a, b, h, 1)});
      if (n >= 4) was += off(f, s, h, upper ? 1 : 0), is += off(a, s, h, upper ? 1 : 0);
    }
    std::printf("%d lines: a moving edge, off the picture by %.2f levels, the lines' mean by %.2f\n", h, is / 4, was / 4);
    check(own == 0, "the field's own lines as they came");
    check(apart == 0, "in strips the same as whole");
    check(is < 0.6 * was, "a slanted edge nearer to the picture than the lines' mean");
    // Two fields in one take: the end of the one before with the start of this one (the screen was late)
    {
      Screen late, on_time;
      Px frame = field(scene(h, 0), h, false);
      late.put(frame.data(), q.data(), kW, h, 0, 256, 256, 1, false), on_time.put(frame.data(), q.data(), kW, h, 0, h, h, 1, false);
      const Px next = field(scene(h, 6), h, true);
      std::copy_n(next.begin(), 128 * kW * 4, frame.begin());
      late.put(frame.data(), q.data(), kW, h, 0, h, 128, 2, true), on_time.put(frame.data(), q.data(), kW, h, 0, 128, 128, 2, true);
      const Px a = read(late.texture(), h), b = read(on_time.texture(), h);
      int most = 0;
      for (int y = 0; y < h; y++)
        for (int x = 0; y < 120 || y >= 264 ? x < kW * 4 : false; x++) most = std::max(most, std::abs(a[static_cast<size_t>(y) * kW * 4 + x] - b[static_cast<size_t>(y) * kW * 4 + x]));
      check(most == 0, "two fields in one take, as one by one");
    }
    // A still picture with lines one high, which one field alone cannot have: whole after the first few
    Px still = scene(h, 0);
    for (const int y : {101, 200, 301})
      std::fill_n(still.begin() + y * kW * 4, 150 * 4, uint8_t{255}); // (clear of the edge: across one the bound gives way, as Smooth lines')
    for (int n = 0; n < 6; n++) whole.put(field(still, h, n % 2).data(), q.data(), kW, h, 0, h, h, n + 100, n % 2);
    const Px a = read(whole.texture(), h);
    int most = 0;
    for (size_t i = 0; i < a.size(); i++)
      if (i / (kW * 4) >= 10 && i / (kW * 4) < static_cast<size_t>(h) - 10) most = std::max(most, std::abs(a[i] - still[i]));
    std::printf("a still picture: %d levels off at most\n", most);
    check(most <= 2, "a still picture is whole");
    // On noisy lines half of the way from Smooth lines' (here the lines' mean) to what a clean line gets
    {
      const std::vector<float> noisy(h, 1.f);
      Screen clean, half;
      Px f;
      for (int n = 0; n < 4; n++) {
        f = field(scene(h, 6 * n), h, n % 2);
        clean.put(f.data(), q.data(), kW, h, 0, h, h, n + 1, n % 2), half.put(f.data(), noisy.data(), kW, h, 0, h, h, n + 1, n % 2);
      }
      const double all = off(read(clean.texture(), h), f, h, 1), some = off(read(half.texture(), h), f, h, 1);
      check(all > 0.5 && std::abs(some / all - 0.5) < 0.1, "half as far on noisy lines");
    }
    // Every picture unlike the last, up to the frame's edges: made up from the picture's first line to its last (PAL: all
    // but 2 lines at the top; NTSC: all but 4 at either end), the black ones beside it as they come
    {
      Screen edge;
      Px f;
      for (int n = 0; n < 4; n++) {
        f = Px(static_cast<size_t>(kW) * h * 4, 255);
        for (size_t i = 0; i < f.size(); i++)
          if (i % 4 < 3) f[i] = static_cast<uint8_t>((i / 4 % kW * 7 + i / 4 / kW * 13 + n * 90) % 256);
        edge.put(f.data(), q.data(), kW, h, 0, h, h, n + 1, n % 2);
      }
      const Px e = read(edge.texture(), h);
      const int top = h == 576 ? 2 : 4, foot = h == 576 ? 576 : 480;
      bool right = true;
      for (int y = 0; y < h; y++) { // (the last field is an upper one: its own lines are the even ones)
        const bool same = std::equal(e.begin() + y * kW * 4, e.begin() + (y + 1) * kW * 4, f.begin() + y * kW * 4);
        right = right && same == (y % 2 == 0 || y < top || y >= foot);
      }
      check(right, "made up from the picture's first line to its last, and not beside it");
    }
  }
  check(glGetError() == GL_NO_ERROR, "no OpenGL error");
  return failed ? 1 : 0;
}
