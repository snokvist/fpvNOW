// SPDX-License-Identifier: GPL-2.0-only
#include "propwash.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <string>

#include "propwash_art.h"

namespace fpv {

namespace {

constexpr Rgba kWhite{1, 1, 1, 1}, kInk{11 / 255.f, 11 / 255.f, 12 / 255.f, 1}, kOrange{1, 90 / 255.f, 31 / 255.f, 1};
constexpr Rgba kBurnt{184 / 255.f, 70 / 255.f, 26 / 255.f, 1}; // (white words on it: 5 to 1; on kOrange not 3)

constexpr double kRiseS = 0.3, kSpinS = 1.4, kSpinDeg = 960; // the menu opens
constexpr double kFlickS = 0.42, kFlickDeg = 120;            // another tab
constexpr double kPaintS = 0.25, kWetS = 0.17, kWetAfterS = 0.13; // the stroke, and its torn end lighting up

// A stroke: its torn end begins this far after the words; and never shorter than this, so that it stays a stroke
constexpr float kAfterWordsDp = 7, kShortestDp = 108;

double part(double t, double of) { return std::clamp(t / of, 0.0, 1.0); }
double slowing(double t, double power) { return 1 - std::pow(1 - t, power); } // 0..1, fast at first

} // namespace

void PropWash::opened(double now) {
  _from = _opened = now, _painted = now + 0.13, _flick = 0;
  _until = now + kSpinS;
}

void PropWash::chosen(double now) {
  _flick = std::min(flick(now) + kFlickDeg, 4 * kFlickDeg), _flicked = now; // (on from where it is)
  _painted = now + 0.02;
  _until = std::max(moving(now) ? _until : 0, now + std::max(kFlickS, 0.02 + std::max(kPaintS, kWetAfterS + kWetS)));
  _from = now;
}

double PropWash::flick(double now) const { return _flick * (1 - slowing(part(now - _flicked, kFlickS), 3)); }

void PropWash::prop(Painter &p, float x, float y, float dp, double now) const {
  const int px = static_cast<int>(std::lround(kPropDp * dp));
  const double up = part(now - _opened, kRiseS);
  // (up a little too far, and back)
  const double off = up < 0.72 ? 56 - 59 * slowing(up / 0.72, 2.5) : -3 * (1 - (up - 0.72) / 0.28);
  const float turn = static_cast<float>(-(kSpinDeg * (1 - slowing(part(now - _opened, kSpinS), 3.2)) + flick(now)) * M_PI / 180);
  x = std::round(x), y = std::round(y + static_cast<float>(off) * dp);
  const auto layer = [&](const char *name, const char *path, Rgba c, float a) {
    p.mask(p.drawing(name, path, px, px, [k = static_cast<float>(px) / art::kPropBox](float v) { return v * k; }, art::kPropBox), x, y, c, a);
  };
  layer("edge", art::kPropEdge, kWhite, 0);
  layer("ring", art::kPropRing, kInk, 0);
  layer("room", art::kPropRoom, kWhite, turn);
  layer("blades", art::kPropBlades, kOrange, turn);
  layer("hub", art::kPropHub, kInk, turn);
}

void PropWash::stroke(Painter &p, float x, float y, float w, float h, float text_end, int tab, double now) const {
  constexpr int kShapes = std::size(art::kStrokes);
  const art::Stroke &s = art::kStrokes[tab % kShapes];
  const bool over = tab / kShapes % 2; // (upside down: six tabs, no two alike)
  const float k = h / art::kStrokeH, dp = h / 42; // (the row is 42 dp high)
  const float torn = (art::kStrokeW - art::kStrokeEnd) * k;
  const int iw = static_cast<int>(std::lround(std::clamp(text_end - x + kAfterWordsDp * dp + torn, kShortestDp * dp, w))), ih = static_cast<int>(std::lround(h));
  // the middle gives or takes what is over; both ends stay as they are drawn
  constexpr float kHead = 70;
  const float mid = (static_cast<float>(iw) - torn - kHead * k) / (art::kStrokeEnd - kHead);
  const auto along = [=](float v) {
    return v < kHead ? v * k : v < art::kStrokeEnd ? kHead * k + (v - kHead) * mid : static_cast<float>(iw) - (art::kStrokeW - v) * k;
  };
  const std::string n = std::to_string(tab);
  const Painter::Mask whole = p.drawing("stroke" + n, s.whole, iw, ih, along, art::kStrokeH, over), end = p.drawing("end" + n, s.end, iw, ih, along, art::kStrokeH, over);
  x = std::round(x), y = std::round(y);
  const double t = now - _painted;
  const float all = static_cast<float>(iw), head = std::round(kHead * k), end_at = 1 - std::round(torn) / all;
  const float now_long = std::round(all * static_cast<float>(slowing(part(t, kPaintS), 2.5))), tail = std::min(std::round(torn), now_long - head);
  if (tail <= 0)
    return;
  // it grows: its start in place, its torn end pushed on by the middle
  p.mask(whole, x, y, head, kBurnt, 0, head / all);
  p.mask(whole, x + head, y, now_long - head - tail, kBurnt, head / all, end_at);
  p.mask(whole, x + now_long - tail, y, tail, kBurnt, end_at, 1);
  Rgba wet = kOrange;
  wet.a = static_cast<float>(part(t - kWetAfterS, kWetS));
  p.mask(end, x + now_long - tail, y, tail, wet, end_at, 1);
}

} // namespace fpv
