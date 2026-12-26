// SPDX-License-Identifier: GPL-2.0-only
#include "stick_nav.h"

#include <cmath>
#include <cstdlib>
#include <utility>

namespace fpv {

namespace {

// Of the sticks' 0..1023 (988..2012 us, the middle 512)
constexpr int kMiddle = 512, kLow = 100;  // the throttle is down (under 1088 us)
constexpr int kCorner = 405;              // both down (under 1095 us; a stick in its corner may stop at 1065): where they open it. INAV takes one of them above 1100 us for the middle
constexpr int kOut = 250, kAside = 150, kBack = 120; // a step's stick out, the other one then, and both in the middle again
constexpr double kStaleS = 0.5; // without a packet for so long nothing goes on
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
  if (!l) {
    const auto armed = _armed; // (stays known: armed when it is back, the menu closes)
    *this = {}, _armed = armed;
    return {};
  }
  _wait = 0;
  if (now < _asked)
    _off_at = 0;
  if (now < _asked || now - _asked > kStaleS) // (the caller stood still, or its clock was set: nobody saw what the sticks did meanwhile. What
    _low = _corner = 0, _held = Nav::Close;   //  the flight controller said holds, and that it was not armed: arming now closes the menu)
  _asked = now;
  const double silent = std::abs(now - l->sticks_at); // (a packet of later than now: the clock was set back)
  if (l->steady[0] < 0 || silent > kStaleS || l->steady_arm < 0) { // (or three packets that do not agree on channel 5)
    _corner = 0, _held = Nav::Close;
    if (silent > 3)
      _low = 0;
    return {};
  }
  if (std::exchange(_arm, l->steady_arm) == 1 && _arm == 0)
    _off_at = now, _flies = false; // (what it said before that counts no more: its battery may be out by now)
  const bool says = !l->mode.empty() && l->mode_at > _off_at;
  if (says)
    _flies = flies(l->mode);
  const bool armed = _arm == 1 || _flies, was = _armed.value_or(true), low = l->steady[2] < kLow && !armed;
  _armed = armed;
  if (!low)
    _low = 0;
  else if (_low == 0)
    _low = now;
  const bool down = low && ((says && l->mode_at >= _low && l->mode_at <= now) || now - _low >= kLandedS); // (said since the throttle is low; later than now: before the clock was set back)
  if (low && !down && (l->mode.empty() || std::abs(now - l->mode_at) >= kLandedS)) // (its word comes about once a second: not worth a number)
    _wait = static_cast<int>(std::ceil(kLandedS - (now - _low)));
  const int roll = l->steady[0] - kMiddle, pitch = l->steady[1] - kMiddle, yaw = l->steady[3] - kMiddle;
  const bool corner = low && std::abs(yaw) <= kOut && roll < -kCorner && pitch < -kCorner;
  if (!corner)
    _corner = 0;
  else if (_corner == 0) // (also while the throttle still has to be low for longer: held for that long, it opens)
    _corner = now;
  if (!down || std::abs(yaw) > kOut) {
    _held = Nav::Close;
    return armed && !was ? std::optional(Nav::Close) : std::nullopt; // (just armed: the menu goes)
  }
  if (corner) {
    _held = Nav::Open;
    if (l->sticks_at - _corner < kHoldS)
      return {};
    _corner = INFINITY; // (once, until they leave it)
    return Nav::Open;
  }
  if (std::abs(roll) < kBack && std::abs(pitch) < kBack)
    _held.reset();
  if (_held) { // (up and down go on while a packet says so, not only the clock; the others: once each time)
    const bool out = *_held == Nav::Up ? pitch > kOut : *_held == Nav::Down && pitch < -kOut;
    if (!out || l->sticks_at < _again)
      return {};
    _again = now + kRepeatS;
    return _held;
  }
  if (std::abs(pitch) > kOut && std::abs(roll) < kAside)
    _held = pitch > 0 ? Nav::Up : Nav::Down;
  else if (std::abs(roll) > kOut && std::abs(pitch) < kAside)
    _held = roll > 0 ? Nav::Select : Nav::Back;
  _again = now + kFirstS;
  return _held;
}

} // namespace fpv
