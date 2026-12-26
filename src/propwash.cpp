// SPDX-License-Identifier: GPL-2.0-only
#include "propwash.h"

#include <algorithm>
#include <cmath>

#include "propwash_art.h"

namespace fpv {

namespace {

constexpr Rgba kWhite{1, 1, 1, 1}, kInk{11 / 255.f, 11 / 255.f, 12 / 255.f, 1};

constexpr double kRiseS = 0.3, kSpinS = 1.4, kSpinDeg = 960; // the menu opens
constexpr double kFlickS = 0.42, kFlickDeg = 120;            // another tab

// The mark: how long the pill is on its way, the blade (a turn from one blade to the next, a little too far and back), and
// the words: they wait until the blade's edge is there, then keep just ahead of it; those it leaves go back
constexpr double kSlideS = 0.2, kSwingS = 0.34, kSwingDeg = 120, kUntouchedS = 0.06, kPushS = 0.24;
constexpr double kNoBladeS = 0.06, kComesAfterS = 0.13; // (as the menu opens: from where no blade is in the pill, a little later)
constexpr double kTrailDeg = 17;                       // the blade's trail, this far after it
constexpr float kHubXDp = -26, kHubYDp = -10;          // the great prop's hub, from the pill's top left

double part(double t, double of) { return std::clamp(t / of, 0.0, 1.0); }
double slowing(double t, double power) { return 1 - std::pow(1 - t, power); } // 0..1, fast at first
double over(double t) { return 1 + 2.1 * std::pow(t - 1, 3) + 1.1 * std::pow(t - 1, 2); } // ... and a little over 1 before its end

// set: whose drawings (each has them in its own size)
void draw_prop(Painter &p, const std::string &set, float x, float y, int px, float turn) {
  const auto layer = [&](const char *name, const char *path, Rgba c, float a) {
    p.mask(p.drawing(set + name, path, px, art::kPropBox), x, y, c, a);
  };
  layer("edge", art::kPropEdge, kWhite, 0);
  layer("ring", art::kPropRing, kInk, 0);
  layer("room", art::kPropRoom, kWhite, turn);
  layer("blades", art::kPropBlades, skin::kOrange, turn);
  layer("hub", art::kPropHub, kInk, turn);
}

} // namespace

void spinning_prop(Painter &p, float x, float y, int px, double now) {
  constexpr double kTurnS = 1.5;
  draw_prop(p, "notice ", std::round(x), std::round(y), px, static_cast<float>(2 * M_PI * std::fmod(now, kTurnS) / kTurnS));
}

void PropWash::opened(double now, int tab) {
  _from = _opened = now, _flick = 0;
  _until = now + kSpinS;
  _tab = tab, _row = static_cast<float>(tab), _pushed.fill(0);
  _swung = now + kComesAfterS - kNoBladeS, _swung_least = kNoBladeS, _turn = kSwingDeg;
}

void PropWash::chosen(double now, int tab, bool other_tabs) {
  static_assert(kFlickS >= kSwingS && kFlickS >= kSlideS && kFlickS >= kUntouchedS + kPushS);
  _flick = std::min(flick(now) + kFlickDeg, 4 * kFlickDeg), _flicked = now; // (on from where it is)
  _until = std::max(moving(now) ? _until : 0, now + kFlickS);
  _from = now;
  std::array<float, 8> aside = {};
  if (!other_tabs)
    for (size_t i = 0; i < aside.size(); i++)
      aside[i] = pushed(static_cast<int>(i), now);
  _pushed = aside, _row = row(now), _turn = std::fmod(turn(now), kSwingDeg) + kSwingDeg; // (its blades are alike)
  _tab = tab, _swung = now, _swung_least = 0;
}

double PropWash::swing(double now) const { return std::max(now - _swung, _swung_least); }

double PropWash::turn(double now) const { return _turn * (1 - over(part(swing(now), kSwingS))); }

float PropWash::row(double now) const {
  return _row + (static_cast<float>(_tab) - _row) * static_cast<float>(slowing(part(swing(now), kSlideS), 3));
}

float PropWash::pushed(int tab, double now) const {
  const float was = _pushed.at(static_cast<size_t>(tab));
  if (tab == _tab)
    return was + (1 - was) * static_cast<float>(over(part(swing(now) - kUntouchedS, kPushS)));
  return was * static_cast<float>(1 - slowing(part(swing(now), kPushS), 3));
}

double PropWash::flick(double now) const { return _flick * (1 - slowing(part(now - _flicked, kFlickS), 3)); }

void PropWash::prop(Painter &p, float x, float y, float dp, double now) const {
  const int px = static_cast<int>(std::lround(kPropDp * dp));
  const double up = part(now - _opened, kRiseS);
  // (up a little too far, and back)
  const double off = up < 0.72 ? 56 - 59 * slowing(up / 0.72, 2.5) : -3 * (1 - (up - 0.72) / 0.28);
  const float turn = static_cast<float>(-(kSpinDeg * (1 - slowing(part(now - _opened, kSpinS), 3.2)) + flick(now)) * M_PI / 180);
  x = std::round(x), y = std::round(y + static_cast<float>(off) * dp);
  draw_prop(p, "menu ", x, y, px, turn);
}

void PropWash::mark(Painter &p, float x, float y, float w, float h, float step, double now) const {
  const float dp = h / 42; // (the row is 42 dp high)
  const Painter::Rounded pill{std::round(x), std::round(y + row(now) * step), w, h, h / 2};
  p.rect(pill.x, pill.y, pill.w, pill.h, skin::kFillStrong, pill.r);
  const int px = static_cast<int>(std::lround(art::kBladesBox / art::kBladesPerDp * dp));
  const Painter::Mask blades = p.drawing("mark", art::kBlades, px, art::kBladesBox);
  const float bx = std::round(pill.x + kHubXDp * dp - static_cast<float>(px) / 2), by = std::round(pill.y + kHubYDp * dp - static_cast<float>(px) / 2);
  const double to_go = turn(now);
  Rgba trail = skin::kOrange;
  trail.a = 0.35f;
  p.mask(blades, bx, by, trail, static_cast<float>((to_go * 1.12 + kTrailDeg) * M_PI / 180), &pill);
  p.mask(blades, bx, by, skin::kOrange, static_cast<float>(to_go * M_PI / 180), &pill);
}

} // namespace fpv
