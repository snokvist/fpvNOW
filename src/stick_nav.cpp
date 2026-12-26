// SPDX-License-Identifier: GPL-2.0-only
#include "stick_nav.h"

#include <cmath>
#include <cstdlib>
#include <utility>

namespace fpv {

namespace {

// Of the sticks' 0..1023 (988..2012 us, the middle 512)
constexpr int kMiddle = 512, kLow = 100;  // the throttle is down (under 1088 us)
constexpr int kCorner = 300;              // out by so much: in the opening's corner
constexpr int kOut = 250, kBack = 120;    // a step's stick out, and in the middle again
constexpr double kHoldS = 1, kStaleS = 0.5; // the opening held; without a packet for so long nothing goes on
constexpr double kFirstS = 0.5, kRepeatS = 0.2; // up and down held

// What the flight controller says: it flies (Betaflight: the mode without *, ! or ? at its end; INAV: other than its
// three words on the ground). It also knows of a quad armed by its sticks, which channel 5 does not
bool flies(const std::string &mode) {
  if (mode.empty() || mode == "OK" || mode == "WAIT" || mode == "!ERR")
    return false;
  return mode == "!FS!" || std::string("*!?").find(mode.back()) == std::string::npos;
}

} // namespace

std::optional<Nav> StickNav::step(const ElrsLink *l, double now) {
  if (!l || l->steady[0] < 0 || now - l->sticks_at > kStaleS) {
    _corner = 0, _rest = true, _held.reset();
    return {};
  }
  constexpr double kModeS = 10; // (a mode this old says nothing: its battery may be out)
  const bool flying = flies(l->mode) && now - l->mode_at < kModeS;
  if (l->steady_arm != 0 || flying) {
    _corner = 0, _rest = true, _held.reset();
    // (just armed: the menu goes. Three packets that do not agree yet: neither)
    if ((l->steady_arm == 1 || flying) && !std::exchange(_armed, true))
      return Nav::Close;
    return {};
  }
  _armed = false;
  const int roll = l->steady[0] - kMiddle, pitch = l->steady[1] - kMiddle, yaw = l->steady[3] - kMiddle;
  const bool low = l->steady[2] < kLow;
  if (low && roll < -kCorner && pitch < -kCorner && yaw > kCorner) {
    _held.reset();
    if (_corner == 0)
      _corner = now;
    if (_corner > 0 && l->sticks_at - _corner >= kHoldS) {
      _corner = -1, _rest = true; // (once, until they leave it)
      return Nav::Toggle;
    }
    return {};
  }
  _corner = 0;
  const bool middle = std::abs(roll) < kBack && std::abs(pitch) < kBack;
  if (middle && std::abs(yaw) < kBack)
    _rest = false;
  if (middle)
    _held.reset();
  if (!low || _rest || std::abs(yaw) > kOut)
    return {};
  if (_held) {
    if ((*_held == Nav::Up && pitch > kOut) || (*_held == Nav::Down && pitch < -kOut)) {
      if (l->sticks_at < _again) // (a packet says so, not only the clock)
        return {};
      _again = now + kRepeatS;
      return _held;
    }
    return {}; // (roll: once each time it is out)
  }
  const bool up_down = std::abs(pitch) > kOut && std::abs(roll) < kOut / 2 + 25, sideways = std::abs(roll) > kOut && std::abs(pitch) < kOut / 2 + 25;
  if (!up_down && !sideways)
    return {};
  _held = up_down ? pitch > 0 ? Nav::Up : Nav::Down : roll > 0 ? Nav::Select : Nav::Back;
  _again = now + kFirstS;
  return _held;
}

} // namespace fpv
