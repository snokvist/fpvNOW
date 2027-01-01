// SPDX-License-Identifier: GPL-2.0-only
// The front panel of an Eachine ground (a Radxa Zero 3W in it): its stick and two buttons on the board's pins, as a gamepad has
// them: up, down, right or pressed A, left B, the button beside it Start; and the record button. Nothing where the pins are not there.
#pragma once
#include <cstdint>
#include <vector>

#include "gamepad.h"

namespace fpv {

class Panel {
public:
  Panel();
  ~Panel();
  Panel(const Panel &) = delete;
  Panel &operator=(const Panel &) = delete;
  int fd() const { return _fd; } // readable: something was pressed or let go; -1: no panel
  // What was pressed since the last time, and up or down again while held (evdev codes, as Gamepad::read). Never waits
  std::vector<unsigned> read(double now);

private:
  int _fd = -1;
  uint64_t _down = 0; // a bit for each of kPins (panel.cpp)
  double _rest[8] = {}; // no change of it counts before then: contacts bounce
  PadKeys _keys;
};

} // namespace fpv
