// SPDX-License-Identifier: GPL-2.0-only
// The stick line (src/stick_line.h): none at zero throttle, longer with more; to the side of the stick, all of it, and as far to the left as to the right;
// stronger when it is steered, gone in flips and when nobody flies; the same however often it is asked for. Then drawn on grey: as strong as it says, black
// around the orange, and nothing beside the picture. With a folder as argument: pictures there (PPM).
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "../src/stick_line_painter.h"
#include "../tools/headless_gl.h"

using namespace fpv;
using Heads = std::vector<StickLine::Head>;

static int failed = 0;
#define CHECK(x) ((x) ? void() : void((failed++, std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x))))

static RcChannels radio(float roll, float pitch, float throttle, float yaw, bool arm = true, bool heard = true) {
  RcChannels c;
  c.heard = heard, c.ch.fill(992);
  const float k[4] = {roll, pitch, throttle, yaw};
  for (size_t i = 0; i < 4; i++)
    c.ch[i] = static_cast<uint16_t>(std::lround(992 + 819.5f * k[i]));
  c.ch[4] = arm ? 1792 : 191;
  return c;
}
static float tip(const Heads &h, size_t i) { return h[h.size() - 1 - i].at[1][0]; } // (the i-th from the quad: to the right)

int main(int argc, char **argv) {
  const StickLine::Quad quad;
  const auto at = [&](float roll, float pitch, float throttle, float yaw, float power = 0.5f) { return StickLine::heads({roll, pitch, throttle, yaw}, power, quad); };
  CHECK(at(0, 0, -1, 0).empty() && at(0, 0, -0.92f, 0).empty());
  for (size_t n = 0, k = 0; k <= 20; k++) { // ever longer, to eight
    const size_t now = at(0, 0, -1 + static_cast<float>(k) / 10, 0).size();
    CHECK(now >= n && now <= 8), n = now;
    if (k == 20)
      CHECK(n == 8);
    if (k == 7)
      CHECK(n >= 4 && n <= 6); // (35 %: at 54 km/h)
  }
  for (const auto &[roll, yaw] : {std::pair(0.3f, 0.f), std::pair(0.6f, 0.f), std::pair(0.f, 0.3f), std::pair(0.2f, 0.2f)}) {
    const Heads right = at(roll, 0, 0.2f, yaw), left = at(-roll, 0, 0.2f, -yaw);
    CHECK(right.size() >= 5 && right.size() == left.size());
    for (size_t i = 0; i < std::min(right.size(), left.size()); i++)
      CHECK(tip(right, i) > -0.01f && std::abs(tip(right, i) + tip(left, i)) < 1e-3f && (i == 0 || tip(right, i) > tip(right, i - 1) - 0.02f));
  }
  const Heads rest = at(0, 0, 0, 0), up = at(0, -0.3f, 0, 0), ahead = at(0, 0.3f, 0, 0);
  CHECK(std::abs(tip(rest, 3)) < 1e-4f && up.front().at[1][1] > rest.front().at[1][1] + 0.1f && ahead.front().at[1][1] < rest.front().at[1][1] - 0.1f); // (the stick back: up)
  for (const float power : {0.3f, 0.5f, 0.8f}) // the stick ahead: a way down, all of it in the picture, its heads apart from each other
    for (const float push : {0.25f, 0.4f, 0.6f, 0.8f}) {
      const Heads h = at(0, push, 0.6f, 0, power);
      CHECK(push == 0.8f || h.size() >= 7); // (then it fades: a flip)
      for (size_t i = 0; i < h.size(); i++)
        CHECK(h[i].at[1][1] > -0.75f && (i == 0 || h[i].at[1][1] > h[i - 1].at[1][1] + 0.008f));
      CHECK(h.empty() || h.back().at[1][1] - h.front().at[1][1] > (push < 0.7f ? 0.3f : 0.2f));
    }
  CHECK(rest.back().at[0][1] > -0.79f); // (over the sticks' own display)
  CHECK(at(0, 0, 0.6f, 0, 0.8f).front().at[1][1] > at(0, 0, 0.6f, 0, 0.3f).front().at[1][1] + 0.2f); // (faster: higher in the picture)
  CHECK(at(0.4f, 0, 0, 0).back().seen > rest.back().seen + 0.15f && rest.back().seen > 0.4f && at(0.4f, 0, 0, 0).back().seen < 0.86f);
  CHECK(at(1, 0, 0, 0).empty());
  CHECK(StickLine::heads({0.3f, 0, 0, 0}, 0.5f, {25, 1000}).front().at[1][0] > StickLine::heads({0.3f, 0, 0, 0}, 0.5f, {25, 400}).front().at[1][0] + 0.05f); // (its rates)
  CHECK(StickLine::heads({0, 0, 0, 0}, 0.5f, {45, 670}).front().at[1][1] < rest.front().at[1][1] - 0.1f);                                                    // (a camera that looks up more)
  for (int a = -20; a <= 20; a++) // nothing jumps as a stick goes across
    for (int r = -20; r < 20; r++) {
      const Heads one = at(static_cast<float>(r) / 20, static_cast<float>(a) / 20, 0.6f, 0), two = at(static_cast<float>(r) / 20 + 0.002f, static_cast<float>(a) / 20, 0.6f, 0);
      if (one.size() == two.size() && !one.empty())
        CHECK(std::hypot(one.back().at[1][0] - two.back().at[1][0], one.back().at[1][1] - two.back().at[1][1]) < 0.02f);
    }
  { // the radio's packets, 250 a second: the same however often the window asks
    StickLine l[3];
    Heads h[3];
    for (int k = 0; k < 2500; k++) { // (the first 8 s: for its slow throttle to settle)
      const double t = 92 + k * 0.004;
      for (int i = 0; i < 3; i++) {
        l[i].put(k < 2000 ? radio(0, 0, 0, 0) : radio(0.5f, 0, 0, 0.1f), t);
        if (i > 0 && k % (i == 1 ? 5 : 2) == 0)
          h[i] = l[i].heads(t + 0.001, quad);
      }
      if (k == 2010) { // (40 ms after: on its way)
        h[0] = l[0].heads(t, quad);
        const Heads end = at(0.5f, 0, 0, 0.1f);
        CHECK(!h[0].empty() && tip(h[0], 2) > 0.1f * tip(end, 2) && tip(h[0], 2) < 0.95f * tip(end, 2));
      }
    }
    for (int i = 0; i < 3; i++)
      h[i] = l[i].heads(102, quad);
    CHECK(!h[0].empty() && h[0].size() == h[1].size() && tip(h[0], 3) == tip(h[1], 3) && tip(h[0], 3) == tip(h[2], 3));
    CHECK(std::abs(tip(h[0], 2) - tip(at(0.5f, 0, 0, 0.1f), 2)) < 0.01f);
    l[1].put(radio(-1, 1, -1, -1), 102), h[1] = l[1].heads(102.02, quad); // (one packet read wrong)
    CHECK(!h[1].empty() && std::abs(tip(h[1], 2) - tip(h[0], 2)) < 1e-3f);
    CHECK(!l[0].heads(102.3, quad).empty() && l[0].heads(103.5, quad).empty()); // (silence)
    l[1].put(radio(0, 0, 0, 0, false), 102.1), CHECK(l[1].heads(102.9, quad).empty());   // (disarmed)
    l[2].put(RcChannels{}, 102), CHECK(l[2].heads(102.8, quad).empty());                  // (not heard: as UartSticks says it)
  }
  { // disarmed with the throttle up, which then goes down: nothing when it is armed again
    StickLine l;
    double t = 10;
    const auto fly = [&](float throttle, bool arm, double s) {
      bool any = false;
      for (const double to = t + s; t < to; t += 0.004)
        l.put(radio(0, 0, throttle, 0, arm), t), any |= !l.heads(t, quad).empty();
      return any;
    };
    CHECK(fly(0.6f, true, 2)), fly(0.6f, false, 1), fly(-1, false, 2);
    CHECK(!fly(-1, true, 1) && fly(0.6f, true, 1));
  }
  { // silence: it fades, and comes back so
    StickLine l;
    for (int k = 0; k < 1000; k++)
      l.put(radio(0, 0, 0.6f, 0), 10 + k * 0.004);
    float was = l.heads(14.45, quad).back().seen;
    for (double t = 14.45; t < 15.2; t += 1 / 60.0) {
      const Heads h = l.heads(t, quad);
      const float is = h.empty() ? 0 : h.back().seen;
      CHECK(was - is < 0.15f), was = is;
    }
    CHECK(was == 0);
    l.put(radio(0, 0, 0.6f, 0), 15.5), CHECK(l.heads(15.5, quad).empty() && !l.heads(15.6, quad).empty());
  }
  { // a short push is no leap, and one held is a way down soon
    StickLine l;
    float most = 0, was = 0;
    for (int k = 0; k < 2000; k++) {
      const double t = 10 + k * 0.004;
      l.put(radio(0, k > 1500 ? 0.3f : 0, 0.2f, 0), t);
      if (k >= 1496 && k % 4 == 0) {
        const Heads h = l.heads(t, quad);
        CHECK(!h.empty());
        if (k > 1496)
          most = std::max(most, std::abs(h.back().at[1][1] - was));
        was = h.back().at[1][1];
        if (k >= 1560)
          CHECK(h.front().at[1][1] < was - 0.1f);
      }
    }
    CHECK(most < 0.11f); // (from one picture to the next, of half the width)
  }
  for (const float tilt : {0.f, 25.f, 35.f, 45.f, 60.f}) // the sticks at rest: in the picture, a 16:9 one too, whatever its camera
    for (const float power : {0.33f, 0.5f, 0.8f})
      for (const StickLine::Head &h : StickLine::heads({0, 0, 2 * power - 1, 0}, power, {tilt, 670}))
        CHECK(std::abs(h.at[1][1]) < 0.55f);
  for (const float hover : {0.15f, 0.3f, 0.5f, 0.7f}) { // another quad's throttle: at its hover as the simulator's at its own; ever longer, none at zero, all at full
    const StickLine::Quad other{25, 670, hover};
    const Heads is = StickLine::heads({0.2f, 0, 2 * hover - 1, 0}, hover, other), sim = StickLine::heads({0.2f, 0, -0.4f, 0}, 0.3f, quad);
    CHECK(is.size() == sim.size() && is.size() >= 4 && std::abs(is.back().at[1][1] - sim.back().at[1][1]) < 1e-3f && std::abs(is.front().at[1][0] - sim.front().at[1][0]) < 1e-3f);
    CHECK(StickLine::heads({0, 0, -1, 0}, 0, other).empty() && StickLine::heads({0, 0, 1, 0}, 1, other).size() == 8);
    size_t n = 0;
    for (float t = -1; t <= 1; t += 0.05f)
      CHECK(StickLine::heads({0, 0, t, 0}, 0.5f, other).size() >= n), n = StickLine::heads({0, 0, t, 0}, 0.5f, other).size();
  }
  CHECK(StickLine::heads({1, 0, 0, 0}, 0.5f, {25, 300}).empty() && StickLine::heads({0, 1, 0, 0}, 0.5f, {25, 300}).empty()); // (a flip with low rates)
  if (!headless_gl()) {
    std::printf("%s (not drawn: no graphics without a window here)\n", failed ? "FAILED" : "ok");
    return failed ? 1 : 0;
  }
  StickLinePainter painter;
  constexpr int W = 1280, H = 720;
  GLuint fbo = 0, tex = 0;
  glGenTextures(1, &tex), glBindTexture(GL_TEXTURE_2D, tex), glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, W, H);
  glGenFramebuffers(1, &fbo), glBindFramebuffer(GL_FRAMEBUFFER, fbo), glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
  std::vector<uint8_t> px(W * H * 4);
  const auto draw = [&](const Heads &h, int x, int w) {
    glViewport(0, 0, W, H), glClearColor(0.5f, 0.5f, 0.5f, 1), glClear(GL_COLOR_BUFFER_BIT);
    painter.draw(h, x, 0, w, H, H);
    glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
  };
  const auto pixel = [&](int x, int y) { return &px[static_cast<size_t>((H - 1 - y) * W + x) * 4]; }; // (from the top)
  const StickLine::Head one{{{{-0.5f, 0}, {0, 0}, {0.5f, 0}}}, 9, 0.67f};
  draw({one}, 160, 960); // (4:3 in the middle: 12 pixels wide, its outline 1.9)
  const uint8_t *mid = pixel(640, 360), *black = pixel(640, 353), *out = pixel(640, 349);
  CHECK(std::abs(mid[0] - std::lround(255 * (0.67f + 0.33f * 0.5f))) < 4 && std::abs(mid[1] - std::lround(255 * (0.67f * 0.541f + 0.33f * 0.5f))) < 4 && mid[3] > 200);
  CHECK(black[0] < 90 && std::abs(black[0] - black[1]) < 30 && std::abs(out[0] - 128) < 2);
  const Heads far = {{{{{-1.4f, 0}, {-1.1f, 0}, {-0.9f, 0}}}, 9, 1}, {{{{1.4f, 0.5f}, {1.1f, 0.5f}, {0.9f, 0.5f}}}, 9, 1}};
  draw(far, 160, 960);
  int beside = 0, in = 0;
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++)
      (x < 160 || x >= 1120 ? beside : in) += std::abs(pixel(x, y)[0] - 128) > 2;
  CHECK(beside == 0 && in > 0);
  for (const Heads &h : {at(0, 0, 0.6f, 0), at(0.4f, -0.2f, 1, 0.3f), at(-0.5f, 0, -0.3f, 0)}) { // the rows it says are all it is in
    draw(h, 0, W);
    const auto [from, to] = StickLinePainter::rows(h, 0, W, H);
    int first = H, last = -1;
    for (int y = 0; y < H; y++)
      for (int x = 0; x < W; x++)
        if (std::abs(pixel(x, y)[0] - 128) > 1 || std::abs(pixel(x, y)[2] - 128) > 1)
          first = std::min(first, y), last = y;
    CHECK(from <= first && last < to && first - from < 8 && to - last < 8);
  }
  if (argc > 1) {
    int n = 0;
    for (const Heads &h : {at(0, 0, -0.3f, 0, 0.35f), at(0, 0, 0.2f, 0, 0.6f), at(0, 0, 1, 0, 0.9f), at(0.3f, -0.2f, 0.2f, 0.2f, 0.6f), at(-0.6f, -0.3f, 0.6f, -0.3f, 0.8f), at(0.1f, 0, -0.3f, 0.1f, 0.35f), at(0, 0.1f, 0, 0), at(0, 0.15f, 0, 0), at(0, 0.3f, 0, 0), at(0, 0.6f, 0, 0), at(0.25f, 0.25f, 0, 0), at(0, -0.3f, 0, 0)}) {
      draw(h, 160, 960);
      if (FILE *f = std::fopen((std::string(argv[1]) + "/line-" + std::to_string(n++) + ".ppm").c_str(), "wb")) {
        std::fprintf(f, "P6 %d %d 255\n", W, H);
        for (int y = 0; y < H; y++)
          for (int x = 0; x < W; x++)
            std::fwrite(pixel(x, y), 1, 3, f);
        std::fclose(f);
      }
    }
  }
  std::printf("%s\n", failed ? "FAILED" : "ok");
  return failed ? 1 : 0;
}
