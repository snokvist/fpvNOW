// SPDX-License-Identifier: GPL-2.0-only
// A radio's sticks as steps through the menu (Nav), as waybeam-hub's menu has them: roll, pitch and throttle low with
// yaw right, held a second, opens or closes it; then pitch goes up and down, roll right selects, roll left goes back.
// Only while the quad is disarmed and the throttle is low, and nothing in between is one of Betaflight's stick commands
// (rc_controls.c: with the throttle low they want yaw to a side and pitch or roll in the middle; one of them, yaw right
// alone for half a second, arms a quad without an arm switch: so the opening is taken from all four sticks at once, never
// from yaw first).
#pragma once
#include <optional>

#include "elrs_links.h"
#include "menu.h"

namespace fpv {

class StickNav {
public:
  // As often as the sticks are looked at (40 times a second); l: the link chosen, null: none. now: now_s
  std::optional<Nav> step(const ElrsLink *l, double now);

private:
  bool _armed = false;      // as last known
  double _corner = 0;       // since when the sticks are in the opening's corner (0: they are not)
  bool _rest = true;        // they must come back to the middle first
  std::optional<Nav> _held; // the step the stick is still out for
  double _again = 0;        // ... and when it counts once more
};

} // namespace fpv
