// SPDX-License-Identifier: GPL-2.0-only
// How the HUD's panels (hud.h) lean with the sticks: as the scene does past a quad that rolls, pitches and yaws, a little,
// on a spring; the throttle by its changes alone (it has no middle to come back to). No sticks: back to rest.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>

namespace fpv {

class HudMotion {
public:
  struct Pose { // units: 1/720 of the screen's height; radians
    float x = 0, y = 0, roll = 0, turn = 0;
  };
  // The sticks now (roll, pitch, throttle, yaw: 0..1023; -1 none), at time t (s)
  void step(const std::array<int, 4> &sticks, double t) {
    const auto dt = static_cast<float>(t - _t);
    _t = t;
    const bool any = sticks[0] >= 0;
    const auto at = [&](size_t i) { return any ? std::clamp(static_cast<float>(sticks[i]) / 511.5f - 1, -1.f, 1.f) : 0.f; };
    const float throttle = at(2);
    if (!any || !_had || !(dt >= 0 && dt < 0.5f)) // (it begins, or nothing was drawn for a while: the throttle as it is, no jump)
      _hover = throttle;
    _had = any;
    const float left = std::clamp(dt, 0.f, 0.5f);
    _hover += (throttle - _hover) * (1 - std::exp(-left / kHoverS));
    const float roll = at(0), pitch = at(1), yaw = at(3), climb = throttle - _hover;
    const std::array<float, 4> to{-12 * roll - 10 * yaw, -7 * pitch + 9 * climb, -0.028f * roll, -0.03f * yaw - 0.012f * roll};
    // (in steps the spring is stable at, however seldom it is drawn)
    const int n = std::max(1, static_cast<int>(std::ceil(left / 0.004f)));
    const float h = left / static_cast<float>(n);
    for (int k = 0; k < n; k++)
      for (size_t i = 0; i < 4; i++) {
        _v[i] += (kRate * kRate * (to[i] - _p[i]) - 2 * kDamping * kRate * _v[i]) * h;
        _p[i] += _v[i] * h;
      }
    _moving = false;
    for (size_t i = 0; i < 4; i++) // (what is left would not be seen: a twentieth of a pixel)
      _moving |= std::abs(to[i] - _p[i]) > kSmall[i] || std::abs(_v[i]) > kRate * kSmall[i];
    if (!_moving)
      _p = to, _v = {};
  }
  Pose pose() const { return {_p[0], _p[1], _p[2], _p[3]}; }
  bool moving() const { return _moving; } // (it is not where the sticks put it yet)

private:
  static constexpr float kRate = 13, kDamping = 0.7f, kHoverS = 0.8f; // 1/s; a little over its mark; s
  static constexpr std::array<float, 4> kSmall{0.05f, 0.05f, 1e-4f, 1e-4f};
  std::array<float, 4> _p{}, _v{};
  float _hover = 0;
  double _t = -1e9;
  bool _had = false, _moving = false;
};

} // namespace fpv
