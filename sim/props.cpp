// SPDX-License-Identifier: GPL-2.0-only
#include "props.h"

#include <algorithm>
#include <cmath>

namespace sim {

namespace {

constexpr float kPi = 3.14159265f;
constexpr int kBlades = 3;
constexpr double kIdle = 55, kFull = 400;  // turns a second, a 5 inch quad's
constexpr double kSpool = 0.06, kStop = 0.35; // seconds to follow the throttle; to stand still
constexpr double kShutter = 1.0 / 1000;    // seconds: a camera by day

// The camera: at the origin, x right, y down, z ahead; its lens, and how far it looks up from the quad's own level
constexpr float kLens = 0.577f;            // half the picture's width at this distance: 120 degrees
constexpr float kUp = 14 * kPi / 180;
// The right propeller's middle, in its radii; the left one's is its mirror image
constexpr float kX = 1.80f, kY = 1.10f, kZ = 1.15f;

struct V {
  float x, y, z;
};
float dot(V a, V b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

// Of the turn from 0 to x (in turns), how much a blade of half width h is over, one blade every 1/kBlades from 0
double covered(double x, double h) {
  constexpr double each = 1.0 / kBlades;
  const double n = std::floor(x / each), r = x - n * each;
  return n * 2 * h + std::min(r, h) + std::max(0.0, r - (each - h));
}

} // namespace

Props::Props(int width, int height) {
  const V up{0, -std::cos(kUp), std::sin(kUp)}, ahead{0, std::sin(kUp), std::cos(kUp)};
  const float pixel = 2.f / static_cast<float>(width);
  for (int y = height / 2; y < height; y++)
    for (int x = 0; x < width; x++) {
      const bool right = x >= width / 2;
      const float side = right ? 1.f : -1.f;
      const V ray{((static_cast<float>(x) + 0.5f) * pixel - 1) * side, (((static_cast<float>(y) + 0.5f) / static_cast<float>(height)) * 2 - 1) * 0.75f, kLens};
      const V mid{kX, kY, kZ};
      const float down = dot(ray, up);
      if (down > -1e-3f) // (over the horizon of the propellers' plane)
        continue;
      const float far = dot(mid, up) / down;
      const V p{ray.x * far - mid.x, ray.y * far - mid.y, ray.z * far - mid.z};
      const float u = p.x, v = dot(p, ahead), r = std::sqrt(u * u + v * v);
      const float soft = 1.5f * pixel * far / kLens; // (about a pixel and a half there, in radii)
      Spot s{static_cast<uint32_t>(y * width + x), right, 0, 0, std::clamp((1 - r) / soft + 0.5f, 0.f, 1.f), std::clamp((r - 0.86f) / soft + 0.5f, 0.f, 1.f), 0, 0};
      const float hub = std::clamp((0.17f - r) / soft + 0.5f, 0.f, 1.f);
      s.solid = hub, s.shade = 0.30f + 0.45f * std::clamp(1 - r / 0.10f, 0.f, 1.f);
      if (s.edge <= 0 && s.solid <= 0)
        continue;
      s.angle = std::atan2(v, u) * side / (2 * kPi); // (each turns the other way)
      const float chord = r < 0.45f ? 0.10f + 0.10f * r / 0.45f : 0.20f - 0.10f * (r - 0.45f) / 0.55f; // (wide in the middle)
      s.half = std::min(0.45f / kBlades, chord / (2 * kPi * std::max(r, 0.05f)));
      s.angle -= 0.02f * r; // (swept back a little)
      _spots.push_back(s);
    }
}

void Props::step(double dt, float throttle) {
  dt = std::clamp(dt, 0.0, 0.1);
  const double to = throttle < 0 ? 0 : kIdle + (kFull - kIdle) * std::min(throttle, 1.f);
  _speed += (to - _speed) * (1 - std::exp(-dt / (throttle < 0 ? kStop : kSpool)));
  if (throttle < 0 && _speed < 0.2)
    _speed = 0;
  _turn[0] = std::fmod(_turn[0] + _speed * dt, 1.0);
  _turn[1] = std::fmod(_turn[1] + _speed * 1.013 * dt, 1.0); // (no two motors turn alike)
  _swept = _speed * kShutter;
}

void Props::draw(uint8_t *rgba) const {
  constexpr float kBlade[3] = {52, 50, 56}, kTip[3] = {255, 106, 26};
  const double swept = std::max(_swept, 1e-4);
  for (const Spot &s : _spots) {
    const double a = 1 + s.angle - _turn[s.which];
    const auto blade = static_cast<float>((covered(a + swept / 2, s.half) - covered(a - swept / 2, s.half)) / swept) * s.edge * 0.92f;
    uint8_t *p = rgba + static_cast<size_t>(s.at) * 4;
    for (int c = 0; c < 3; c++) {
      float v = p[c];
      v += (kBlade[c] + (kTip[c] - kBlade[c]) * s.tip - v) * blade;
      v += (255 * s.shade - v) * s.solid;
      p[c] = static_cast<uint8_t>(std::clamp(v, 0.f, 255.f));
    }
  }
}

} // namespace sim
