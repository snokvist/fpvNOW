// SPDX-License-Identifier: GPL-2.0-only
// A small board's graphics chip at its highest clock while this lives (Linux's devfreq): by itself it falls asleep between two pictures, and each then
// takes twice as long. What it was comes back afterwards, also when this program is killed. Where there is no such chip, or no right to it: nothing.
#pragma once
#include <sys/types.h>

#include <string>

namespace fpv {

class GpuClock {
public:
  explicit GpuClock(const std::string &all = "/sys/class/devfreq");
  ~GpuClock();
  GpuClock(const GpuClock &) = delete;
  GpuClock &operator=(const GpuClock &) = delete;

private:
  int _alive = -1; // a pipe: once its last end here is closed, _keeper puts the old one back
  pid_t _keeper = -1;
};

} // namespace fpv
