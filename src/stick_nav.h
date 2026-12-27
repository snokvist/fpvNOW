// SPDX-License-Identifier: GPL-2.0-only
// A radio's sticks as steps through the menu (Nav): roll, pitch and throttle low, held a second, opens it; then pitch
// goes up and down, roll right selects, roll left goes back. Yaw stays in the middle: with the throttle low, yaw to a side is
// where flight controllers have their stick commands, and yaw right with the others in the middle arms a quad that has no arm
// switch. (Betaflight's rc_controls.c and INAV's have none for the opening. Pitch up is Betaflight's camera menu key, where
// one is wired; roll held is INAV's choice of a loaded mission.)
// Only while the quad stands on the ground, as far as that is known: the throttle low and channel 5 off, and its flight
// controller must not have said that it flies; until it says so again, the throttle must have been low for some seconds.
#pragma once
#include <optional>

#include "elrs_links.h"
#include "menu.h"

namespace fpv {

class StickNav {
public:
  // As often as the sticks are looked at (40 times a second); l: the link that steers, null: none. now: on the clock of the link's times
  std::optional<Nav> step(const ElrsLink *l, double now);
  int wait() const { return _wait; } // seconds until the sticks count, the throttle low for that long; 0: they do, or something else is missing
  static constexpr int kHoldS = 1, kLandedS = 5; // the opening held; without the flight controller's word: the throttle low for so long first

private:
  double _asked = 0;              // the last step()
  std::optional<bool> _armed;     // as last known
  int _arm = -1;                  // channel 5, and when it last went off
  double _off_at = 0;
  bool _flies = false;            // what the flight controller said last, also when that is long ago or gone (a new packet rate)
  double _low = 0;                // since when the throttle is low (0: it is not)
  int _wait = 0;
  double _corner = 0;             // since when the sticks are where they open it (0: they are not)
  std::optional<Nav> _held = Nav::Close; // the step the stick is still out for (Close, Open: they must come back first)
  double _again = 0;              // ... and when it counts once more
};

} // namespace fpv
