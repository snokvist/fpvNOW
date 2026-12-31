// SPDX-License-Identifier: GPL-2.0-only
// The HUD (src/hud.h) drawn here on grey: nothing without figures; each panel at its side of the foot, larger at the screen's
// edge than towards the middle; its lines no further in than its ground; a figure that changes moves no other; what leans
// comes to rest, and back. With a folder as argument: its pictures there (PPM), at the sizes given after it (1280x720).
// 77 (skipped): no graphics without a window here.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "../src/hud.h"
#include "../tools/headless_gl.h"

using namespace fpv;

static int failed = 0;
#define CHECK(x) ((x) ? void() : void((failed++, std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x))))

struct Px {
  int r, g, b;
  bool grey() const { return std::abs(r - 128) < 2 && std::abs(g - 128) < 2 && std::abs(b - 128) < 2; }
  bool orange() const { return r > 150 && r - b > 70 && r - g > 40; }
};
struct Screen {
  int w, h;
  GLuint fbo = 0, tex = 0;
  std::vector<uint8_t> px;
  Screen(int w_, int h_) : w(w_), h(h_), px(static_cast<size_t>(w_) * h_ * 4) {
    glGenTextures(1, &tex), glBindTexture(GL_TEXTURE_2D, tex);
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, w, h);
    glGenFramebuffers(1, &fbo), glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
  }
  void draw(Hud &hud, const Overlay &o, double t) {
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glClearColor(128 / 255.f, 128 / 255.f, 128 / 255.f, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    hud.draw(o, w, h, t);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
  }
  Px at(int x, int y) const { // (from the top)
    const uint8_t *p = &px[(static_cast<size_t>(h - 1 - y) * w + x) * 4];
    return {p[0], p[1], p[2]};
  }
  void save(const std::string &name) const {
    FILE *f = std::fopen(name.c_str(), "wb");
    if (!f)
      return;
    std::fprintf(f, "P6 %d %d 255\n", w, h);
    for (int y = 0; y < h; y++)
      for (int x = 0; x < w; x++) {
        const Px p = at(x, y);
        for (const int v : {p.r, p.g, p.b})
          std::fputc(v, f);
      }
    std::fclose(f);
  }
};

static Overlay flying() {
  Overlay o;
  o.quad.head = {"ARMED", 1}, o.quad.time = "2:34", o.quad.big = {"15.4"}, o.quad.unit = "V", o.quad.beside = {"78%"};
  o.quad.bars = {{{0.78f, 0}, {1, 0}}};
  o.quad.rows = {{{"LQ 100%"}, {hud_number(-61, 4) + " dBm"}, {"ACRO"}}, {{"ELRS 250 Hz"}, {hud_number(812, 4) + " mAh"}, {"18.2 A"}}};
  o.video.big = {"-54"}, o.video.unit = "dBm", o.video.beside = {"Lost 0%"};
  o.video.bars[0] = {0.72f, 0};
  o.video.rows = {{{"Digital 36"}, {"38.4 ms"}}, {{"50 fps"}, {"12.0 Mbit/s"}}};
  return o;
}
static Overlay trouble() {
  Overlay o = flying();
  o.quad.big = {"13.1", 2}, o.quad.beside = {"8%", 2}, o.quad.bars = {{{0.08f, 2}, {0.62f, 2}}};
  o.quad.rows[0] = {{"LQ " + hud_number(62, 3) + "%", 2}, {"-104 dBm"}, {"ACRO"}};
  o.video.head = {"ONE-WAY", 1}, o.video.big = {"-86", 2}, o.video.beside = {"Lost 7%", 2}, o.video.bars[0] = {0.08f, 2};
  o.video.rows = {{{"Digital 36"}, {"52.1 ms", 1}}, {{"Repaired 12%", 1}, {"43 fps"}, {hud_number("6.2", 4) + " Mbit/s"}}};
  return o;
}
static Overlay analog() {
  Overlay o;
  o.video.big = {"98"}, o.video.unit = "% lock", o.video.beside = {"R5"}, o.video.bars = {{{0.8f, 0}, {0.3f, 1}}};
  o.video.rows = {{{"5806 MHz"}, {"PAL"}, {"21.4 ms"}}, {{"RX1 24 dB " + hud_number(57, 3) + "%"}, {"RX2 " + hud_number(9, 2) + " dB " + hud_number(43, 3) + "%", 1}}, {{"Gain auto 15/30 dB"}}};
  return o;
}
static Overlay lost() {
  Overlay o;
  o.quad.head = {"ELRS LOST", 2}, o.quad.time = "2:36", o.quad.rows = {{{"ELRS 250 Hz"}}};
  o.video.big = {"R5"}, o.video.rows = {{{"5806 MHz"}}, {{"RX1 searching", 1}}};
  return o;
}

int main(int argc, char **argv) {
  if (!headless_gl()) {
    std::printf("no graphics without a window here\n");
    return 77;
  }
  Hud hud;
  if (argc > 1) {
    double t = 0;
    for (int i = 2; i < std::max(argc, 3); i++) {
      int w = 1280, h = 720;
      if (argc > 2)
        std::sscanf(argv[i], "%dx%d", &w, &h);
      Screen s(w, h);
      const std::string at = std::string(argv[1]) + "/" + std::to_string(w) + "x" + std::to_string(h) + "-";
      for (const auto &[name, o] : {std::pair("flying", flying()), std::pair("trouble", trouble()), std::pair("analog", analog()), std::pair("lost", lost())})
        s.draw(hud, o, t += 10), s.save(at + name + ".ppm");
      Overlay o = flying();
      o.lean = {1000, 700, 430, 700};
      for (int k = 0; k < 60; k++)
        s.draw(hud, o, t += 0.02);
      s.save(at + "leaning.ppm");
    }
    return 0;
  }

  constexpr int W = 1280, H = 720;
  Screen s(W, H);
  { // nothing to show: nothing drawn
    s.draw(hud, Overlay{}, 0);
    int n = 0;
    for (int y = 0; y < H; y++)
      for (int x = 0; x < W; x++)
        n += !s.at(x, y).grey();
    CHECK(n == 0);
  }
  Overlay o = flying();
  s.draw(hud, o, 1);
  { // where the panels are, and that they are seen turned away: the ground's height at the edge, and further in
    const auto ground = [&](int x) { // from .. to
      int a = -1, b = -1;
      for (int y = 0; y < H; y++)
        if (!s.at(x, y).grey())
          a = a < 0 ? y : a, b = y;
      return std::pair(a, b);
    };
    for (const bool right : {false, true}) {
      const auto [a, b] = ground(right ? W - 3 : 2);
      const auto [c, d] = ground(right ? W - 1 - 280 : 280);
      CHECK(a > H / 2 && b < H && b - a > 120);
      CHECK(c > H / 2 && d - c > 60);
      CHECK(d - c < 0.9 * (b - a)); // smaller further in
      CHECK(d < b - 15);            // ... and its foot rises towards the middle
      std::printf("%s: %d px high at the edge, %d at 280\n", right ? "right" : "left", b - a + 1, d - c + 1);
    }
    CHECK(s.at(470, 640).grey() && s.at(W - 471, 640).grey());
    for (int y = 0; y < H / 2; y++)
      for (int x = 0; x < W; x += 3)
        CHECK(s.at(x, y).grey());
  }
  { // the lines end with the ground: past their last orange the ground still goes on
    for (const bool right : {false, true}) {
      int line = 0, ground = 0;
      for (int x = 0; x < W / 2 - 90; x++)
        for (int y = H / 2; y < H; y++) {
          const Px p = s.at(right ? W - 1 - x : x, y);
          if (p.orange())
            line = x;
          if (!p.grey())
            ground = x;
        }
      std::printf("%s: orange up to %d, the ground to %d\n", right ? "right" : "left", line, ground);
      CHECK(line > 150 && line < ground - 20);
    }
  }
  { // one figure changes: the others stay where they are
    const auto was = s.px;
    Overlay n = o;
    n.quad.rows[0][0].text = "LQ " + hud_number(99, 3) + "%";
    n.quad.big.text = "11.1";
    s.draw(hud, n, 2);
    int moved = 0, changed = 0;
    for (int y = 0; y < H; y++)
      for (int x = 0; x < W; x++) {
        const size_t i = (static_cast<size_t>(H - 1 - y) * W + x) * 4;
        if (std::abs(s.px[i] - was[i]) > 2)
          (x < 167 ? changed : moved)++; // (the voltage's last digit ends there)
      }
    CHECK(changed > 50 && moved == 0);
  }
  { // on the right, whose rows end at the edge: how far from the edge what changes reaches. All else stays
    const auto reach = [&](const Overlay &a, const Overlay &b) {
      s.draw(hud, a, 3);
      const auto was = s.px;
      s.draw(hud, b, 4);
      std::pair<int, int> r{W, -1}; // nearest, furthest
      for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
          const size_t i = (static_cast<size_t>(H - 1 - y) * W + x) * 4;
          if (std::abs(s.px[i] - was[i]) + std::abs(s.px[i + 1] - was[i + 1]) > 4)
            r = {std::min(r.first, W - 1 - x), std::max(r.second, W - 1 - x)};
        }
      return r;
    };
    Overlay a, b;
    const auto rows = [&](const std::string &ms, int level) {
      Overlay v = analog();
      v.video.rows = {{{"5843 MHz"}, {"PAL"}, {hud_number(ms, 4) + " ms"}}, {{"RX1 24 dB"}, {"RX2 " + hud_number(9, 2) + " dB", level}}};
      return v;
    };
    a = rows("14.7", 1);
    // (where a figure is: what changes as it alone gets another colour)
    const auto place = [&](auto &&of) {
      b = a, of(b.video).level = of(a.video).level == 1 ? 0 : 1;
      return reach(a, b);
    };
    const auto pal = place([](HudPanel &v) -> Figure & { return v.rows[0][1]; }), rx1 = place([](HudPanel &v) -> Figure & { return v.rows[1][0]; });
    const auto big = place([](HudPanel &v) -> Figure & { return v.big; }), channel = place([](HudPanel &v) -> Figure & { return v.beside; });
    auto now = reach(a, rows("9.8", 1)); // one digit less: only its own place
    std::printf("the latency changes from %d to %d px, PAL is from %d\n", now.first, now.second, pal.first);
    CHECK(now.second > 0 && now.second < pal.first);
    now = reach(a, rows("14.7", 2)); // on its red block: what is beside it stays
    CHECK(now.second > 0 && now.second < rx1.first);
    b = a, b.video.big.level = 2; // (the large figure: neither its unit, nor the channel at the far side)
    now = reach(a, b);
    CHECK(now.second > big.second && now.second < channel.first && now.first > big.first - 12);
    b = a, b.video.rows[1].insert(b.video.rows[1].begin(), {"Third"}); // what comes and goes, first in its row
    CHECK(reach(a, b).first > rx1.second);
  }
  { // it leans with the sticks, comes to rest there, and back
    HudMotion m;
    const std::array<int, 4> middle{512, 512, 300, 512}, right{1023, 512, 300, 512}, none{-1, -1, -1, -1};
    double t = 100;
    m.step(middle, t);
    CHECK(!m.moving() || std::abs(m.pose().x) < 0.1);
    for (int k = 0; k < 5; k++)
      m.step(right, t += 0.016);
    CHECK(m.moving() && m.pose().x < -1);
    float most = 0;
    for (int k = 0; k < 200; k++)
      m.step(right, t += 0.016), most = std::min(most, m.pose().x);
    CHECK(!m.moving() && std::abs(m.pose().x + 12) < 0.1 && most > -13);
    for (int k = 0; k < 400; k++)
      m.step({512, 512, 900, 512}, t += 0.016); // (the throttle held anywhere: at rest)
    CHECK(!m.moving() && std::abs(m.pose().y) < 0.1);
    for (int k = 0; k < 200; k++)
      m.step(none, t += 0.016); // (the link lost)
    CHECK(!m.moving() && m.pose().x == 0 && m.pose().y == 0);
    m.step(right, t += 1000); // (not drawn for long, as under the menu: no leap out of bounds)
    CHECK(std::isfinite(m.pose().x) && std::abs(m.pose().x) < 14);
    // seldom or often drawn: the same way there
    HudMotion a, b;
    a.step(middle, 0), b.step(middle, 0);
    for (int k = 1; k <= 100; k++)
      a.step(right, k * 0.002);
    for (int k = 1; k <= 10; k++)
      b.step(right, k * 0.02);
    CHECK(std::abs(a.pose().x - b.pose().x) < 0.7);
  }
  { // leaning as far as it goes, the panels still reach past the screen's edges
    Overlay n = o;
    for (const auto &st : {std::array<int, 4>{0, 0, 512, 0}, std::array<int, 4>{1023, 1023, 512, 1023}}) {
      n.lean = st;
      for (int k = 0; k < 120; k++)
        s.draw(hud, n, 200 + k * 0.02);
      for (const int x : {0, W - 1}) {
        int n_ground = 0;
        for (int y = H / 2; y < H; y++)
          n_ground += !s.at(x, y).grey();
        CHECK(n_ground > 100);
      }
    }
  }
  CHECK(glGetError() == GL_NO_ERROR);
  std::printf("%s\n", failed ? "FAILED" : "ok");
  return failed != 0;
}
