// SPDX-License-Identifier: GPL-2.0-only
// The stick line: a few arrowheads in the picture along the way a quad's sticks take it, as the lines of a car's reversing camera. From the sticks
// alone: how fast each axis turns, and that it goes on flying the same way through its own picture. So it knows no wind and no sliding, and the
// faster the quad, the less it says. Longer with throttle, none at zero; fainter while the sticks rest; gone in flips. The figures are those of the
// simulator as it comes (game/settings.gd: its lens, and Quad), and were measured with its demo pilot at 54 to 108 km/h.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <mutex>
#include <optional>
#include <vector>

#include "elrs_links.h" // RcChannels

namespace fpv {

class StickLine {
public:
  struct Quad { // (Settings)
    float tilt = 25;  // degrees, its camera up
    float most = 670; // degrees a second with a full stick, roll and pitch; yaw: three quarters of it
    float hover = 0.3f; // the throttle it hovers at
  };
  struct Head {
    std::array<std::array<float, 2>, 3> at; // left end, tip, right end: from the picture's middle, right and up, 1: half of its width
    float wide;                             // its strokes, of 720 to the picture's width
    float seen;                             // 0..1
  };
  // Each packet of the radio that flies, as it comes (at steady time t, s), any thread: what smooths them goes by the packets' own times, not by when the
  // window asks. Two gentle filters in a row: calmer than one as slow
  void put(const RcChannels &c, double t, bool calm = false) { // (calm: each is the middle one of three already)
    const std::lock_guard l(_m);
    hush(_now, t), go(_now, t);
    _now.on = c.heard && (c.ch[4] > 300 || c.ch[13] > 992); // (armed: as the game has it, sim/link.cpp)
    if (!c.heard) // (disarmed they count: else the throttle of then was there for a moment when it is armed again)
      return;
    for (size_t i = 0; i < 4; i++) { // (the middle one of three: one read wrong moves nothing)
      auto &o = _last[i];
      const float is = std::clamp((static_cast<float>(c.ch[i]) - 992) / 819.5f, -1.f, 1.f);
      o = {calm ? is : o[1], calm ? is : o[2], is};
      _now.to[i] = std::max(std::min(o[0], o[1]), std::min(std::max(o[0], o[1]), o[2]));
    }
  }
  bool on() const { // heard and armed, by the last packet
    const std::lock_guard l(_m);
    return _now.on;
  }
  // What is seen at time t, the far ones first
  std::vector<Head> heads(double t, const Quad &q) const {
    State s;
    {
      const std::lock_guard l(_m);
      s = _now;
    }
    hush(s, t), go(s, t);
    return heads(s.k, s.power, q, s.seen, s.rise);
  }
  // k: roll, pitch, throttle, yaw, -1..1; power: the throttle of the last second or so, 0..1; rise: the pitch its near end goes by, a little behind
  static std::vector<Head> heads(std::array<float, 4> k, float power, const Quad &quad, float seen = 1, std::optional<float> rise = {}) {
    std::vector<Head> out;
    k[2] = 2 * as_sim((k[2] + 1) / 2, quad.hover) - 1, power = as_sim(power, quad.hover);
    const float throttle = std::clamp(((k[2] + 1) / 2 - kFrom) / (kFull - kFrom), 0.f, 1.f);
    const float most = quad.most * kDeg, tilt = quad.tilt * kDeg;
    const V body{-rate(k[1], most), -rate(k[3], 0.746f * most), -rate(k[0], most)}; // (x right, y up, z back)
    const float fast = std::sqrt(body[0] * body[0] + body[1] * body[1] + body[2] * body[2]);
    seen *= kStrength * soft(throttle / 0.06f) * (1 - soft((fast / (kDeg * std::min(1.f, quad.most / 670)) - 350) / 250)); // (a flip's: less where a full stick turns less)
    if (!(seen > 0.01f))
      return out;
    const float moved = soft(std::max({std::abs(k[0]), std::abs(k[1]), std::abs(k[3])}) / 0.3f);
    // Down, there is no room under a line that begins at the picture's foot: its far end lay on the near one, or out of the picture. So as the stick goes
    // ahead the near end comes up to the middle, and it is a way down from there. That end a little later than the rest: a short push is no leap
    const float risen = soft(rise.value_or(k[1]) / 0.25f), under = kUnder - 2.3f * risen, lift = 4 * kDeg * risen, most_turn = kTurn - 48 * kDeg * soft(k[1] / 0.25f);
    // The sticks are thought to go back to the middle by and by, a hard turn sooner: it does not go round and round
    const float ease = fast > 1e-3f ? most_turn * (1 - std::exp(-fast * kHeld / most_turn)) / fast : kHeld;
    const V down = camera({0, -1, 0}, tilt), w = camera(body, tilt);
    const float flat = std::max(leans(power) - tilt, kLowest), up = flat - std::min(flat, 0.f) * risen; // (slow, or with a camera that looks up more, it begins lower yet)
    const V ahead{0, std::sin(up), -std::cos(up)};
    std::array<V, 3> turn{V{1, 0, 0}, V{0, 1, 0}, V{0, 0, 1}}; // (its columns: where its right, up and back are then)
    V p{};
    const float n = static_cast<float>(kHeads.size()) * std::pow(throttle, 0.6f);
    float at = 0;
    std::array<float, 2> before{9, 9};
    for (size_t i = 0; i < kHeads.size(); i++) {
      for (; at < kHeads[i] - 1e-4f;) {
        const float h = std::min(0.02f, kHeads[i] - at), f = std::exp(-(at + h / 2) / ease);
        const float a = fast * f * h;
        if (a > 1e-7f) { // (a turn about its own axis w)
          const V x{w[0] / fast, w[1] / fast, w[2] / fast};
          std::array<V, 3> by{};
          for (size_t c = 0; c < 3; c++) {
            V e{};
            e[c] = 1;
            const V cross{x[1] * e[2] - x[2] * e[1], x[2] * e[0] - x[0] * e[2], x[0] * e[1] - x[1] * e[0]};
            for (size_t r = 0; r < 3; r++)
              by[c][r] = e[r] * std::cos(a) + cross[r] * std::sin(a) + x[r] * x[c] * (1 - std::cos(a));
          }
          turn = {of(turn, by[0]), of(turn, by[1]), of(turn, by[2])};
        }
        const V go = of(turn, ahead);
        for (size_t r = 0; r < 3; r++)
          p[r] += go[r] * kSpeed * h;
        at += h;
      }
      const float t = kHeads[i], e = std::min(1.f, seen * (0.8f + 0.45f * moved) * soft(n - static_cast<float>(i)) * (1 - 0.12f * t)), g = 0.3f * (1 + 1.1f * t);
      if (e < 0.01f)
        continue;
      const V way = of(turn, ahead), right = turn[0];
      Head hd{{}, (2.6f + 1.2f * moved) * (1 - 0.12f * t), e};
      bool in = true;
      // (each below the quad's way as `down` is now, not as it is then: else a roll to the right took the near ones to the left)
      for (size_t c = 0; c < 3; c++) {
        const float r = g * (static_cast<float>(c) - 1), a = c == 1 ? 0.8f * g : -1.15f * g;
        V q{};
        for (size_t k2 = 0; k2 < 3; k2++)
          q[k2] = p[k2] + down[k2] * under + right[k2] * r + way[k2] * a;
        q = {q[0], q[1] * std::cos(lift) - q[2] * std::sin(lift), q[1] * std::sin(lift) + q[2] * std::cos(lift)};
        in &= lens(q, hd.at[c]);
      }
      if (!in)
        continue;
      // (between up and down it is seen from its edge: one that lies on the one before it is left out, so that is one arrowhead and no heap)
      hd.seen *= std::clamp((std::hypot(hd.at[1][0] - before[0], hd.at[1][1] - before[1]) - 0.004f) / 0.011f, 0.f, 1.f), before = hd.at[1];
      if (hd.seen > 0.01f)
        out.insert(out.begin(), hd);
    }
    return out;
  }

private:
  using V = std::array<float, 3>;
  struct State {
    std::array<float, 4> to{0, 0, -1, 0}, half{0, 0, -1, 0}, k{0, 0, -1, 0}; // the sticks, and after one filter and two
    float rise = 0, power = 0, seen = 0;
    bool on = false; // heard and armed
    double t = -1e9;
  };
  static constexpr float kDeg = 3.14159265f / 180;
  static constexpr float kEdge = 62.5f * kDeg, kStraight = 0.2f; // half the camera's lens, and 1 - its warp
  static constexpr float kCentre = 70 * kDeg; // (a second, for small sticks)
  static constexpr float kSpeed = 15, kUnder = 1.6f;  // m/s, m: how far apart they are in the picture, and how far down the near ones
  static constexpr float kHeld = 1, kTurn = 95 * kDeg; // s, and how far it turns at most
  static constexpr float kFrom = 0.05f, kFull = 0.8f;  // throttle
  static constexpr float kStrength = 0.67f;
  static constexpr float kRise = 0.1f; // s
  static constexpr float kLowest = -11 * kDeg; // its way in the picture: a camera that looks up steeply sees nothing of the real one
  static constexpr double kSilent = 0.5; // s
  static constexpr std::array<float, 8> kHeads{0.28f, 0.36f, 0.47f, 0.62f, 0.84f, 1.18f, 1.7f, 2.4f}; // s ahead: about evenly apart in the picture

  static float soft(float x) { return x = std::clamp(x, 0.f, 1.f), x * x * (3 - 2 * x); }
  static float rate(float x, float most) { const float a = std::abs(x); return std::copysign(a * kCentre + std::max(0.f, most - kCentre) * a * a, x); }
  static float as_sim(float throttle, float hover) { // (the simulator's hovers at 0.3; the figures here are its)
    return throttle < hover ? throttle * 0.3f / hover : 0.3f + (throttle - hover) * 0.7f / (1 - hover);
  }
  static V of(const std::array<V, 3> &m, const V &v) {
    V o{};
    for (size_t r = 0; r < 3; r++)
      o[r] = m[0][r] * v[0] + m[1][r] * v[1] + m[2][r] * v[2];
    return o;
  }
  static V camera(const V &b, float tilt) { // (the quad's axes in its camera's)
    const float c = std::cos(tilt), s = std::sin(tilt);
    return {b[0], c * b[1] + s * b[2], -s * b[1] + c * b[2]};
  }
  // How far it leans ahead: the more throttle, the further, and the higher in the picture it flies. Less than in level flight, as throttle goes into turns too
  static float leans(float power) {
    constexpr std::array<std::array<float, 2>, 4> to{{{0.33f, 14}, {0.45f, 22}, {0.6f, 28}, {0.8f, 35}}};
    for (size_t i = 1; i < to.size(); i++)
      if (power < to[i][0])
        return kDeg * (to[i - 1][1] + (to[i][1] - to[i - 1][1]) * std::max(0.f, power - to[i - 1][0]) / (to[i][0] - to[i - 1][0]));
    return kDeg * to.back()[1];
  }
  static bool lens(const V &q, std::array<float, 2> &at) { // (game/camera.gd, angle_at the other way round)
    const float off = std::hypot(q[0], q[1]), angle = std::atan2(off, -q[2]);
    if (angle > 1.45f)
      return false;
    const float r = std::tan(angle * kStraight) / std::tan(kStraight * kEdge) / std::max(off, 1e-6f);
    return at = {q[0] * r, q[1] * r}, true;
  }
  static void hush(State &s, double t) { // (no packet for long: it fades from then on)
    if (s.on && t - s.t > kSilent)
      go(s, s.t + kSilent), s.on = false;
  }
  static void go(State &s, double t) { // on to t, the sticks as they were put last
    const auto dt = static_cast<float>(std::clamp(t - s.t, 0.0, 5.0));
    s.t = std::max(s.t, t);
    { // (the pitch after a third one, kRise: exact for any dt, from k and half as they were)
      const float r = 1 / 0.03f, q = 1 / kRise, a = s.half[1] - s.to[1], b = s.k[1] - s.to[1], n = q * a * r / (q - r), m = (q * b - n) / (q - r);
      s.rise = s.to[1] + (s.rise - s.to[1] - m) * std::exp(-dt * q) + (m + n * dt) * std::exp(-dt * r);
    }
    for (size_t i = 0; i < 4; i++) { // (exact for any dt)
      const float e = std::exp(-dt / (i == 2 ? 0.1f : 0.03f)), x = dt / (i == 2 ? 0.1f : 0.03f), a = s.half[i] - s.to[i], b = s.k[i] - s.to[i];
      s.half[i] = s.to[i] + a * e, s.k[i] = s.to[i] + (b + a * x) * e;
    }
    s.power += ((s.to[2] + 1) / 2 - s.power) * (1 - std::exp(-dt / 1.f));
    s.seen += ((s.on ? 1.f : 0.f) - s.seen) * (1 - std::exp(-dt / 0.08f));
  }

  mutable std::mutex _m;
  State _now;
  std::array<std::array<float, 3>, 4> _last{{{0, 0, 0}, {0, 0, 0}, {-1, -1, -1}, {0, 0, 0}}};
};

} // namespace fpv
