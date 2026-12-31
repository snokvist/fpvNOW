// SPDX-License-Identifier: GPL-2.0-only
// This computer's own battery, for the picture: said only as it runs low, on battery.
#pragma once
#include <string>

#include "window.h" // Figure

namespace fpv {

class OwnBattery {
public:
  explicit OwnBattery(std::string sys = "/sys/class/") : _sys(std::move(sys)) {} // (another folder: the test)
  // Often: it is looked at every 10 s. "DECK 18%" at 20 % and under (level 1), from 10 % on badly low (2); else "", so on the charger too
  const Figure &low(double now);

private:
  std::string _sys;
  double _next = 0;
  Figure _low;
};

} // namespace fpv
