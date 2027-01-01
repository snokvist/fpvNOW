// SPDX-License-Identifier: GPL-2.0-only
// A small board's graphics chip and processor at their highest clocks while this lives (Linux's devfreq and cpufreq): by themselves they slow down between two
// pictures, and each picture then takes up to twice as long. What they were comes back afterwards, also when this program is killed. Where there is
// no such thing, or no right to it: nothing.
#pragma once
#include <sys/types.h>

#include <string>

namespace fpv {

class BoardClocks {
public:
  explicit BoardClocks(const std::string &graphics = "/sys/class/devfreq", const std::string &processor = "/sys/devices/system/cpu/cpufreq");
  ~BoardClocks();
  BoardClocks(const BoardClocks &) = delete;
  BoardClocks &operator=(const BoardClocks &) = delete;

private:
  int _alive = -1; // a pipe: once its last end here is closed, _keeper puts the old ones back
  pid_t _keeper = -1;
};

} // namespace fpv
