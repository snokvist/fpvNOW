// SPDX-License-Identifier: GPL-2.0-only
// The ExpressLRS receiver on a serial port and its sticks' steps, on a thread of its own for as long as fpvNOW runs: so it is
// known that the throttle stayed low and nobody armed while the window stands still (another adapter opens, Analog/Digital).
#pragma once
#include <condition_variable>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "crsf_serial.h"
#include "stick_nav.h"

namespace fpv {

class UartSticks {
public:
  struct State {
    std::optional<ElrsLink> link; // none: no receiver found
    std::string words;            // how it stands
    std::optional<Nav> nav;       // a step just made. Older ones are dropped (made for a picture that stood still), but for Close
    int wait = 0;                 // StickNav::wait()
  };
  UartSticks() : UartSticks([] { return CrsfSerial::ports(); }, true) {}
  UartSticks(std::function<std::vector<std::string>()> where, bool thread); // (the tests: other ports; no thread, but tick())
  ~UartSticks();
  void set(bool on, bool steers); // the receiver is wanted; its sticks move the menu
  State look(double now);         // each step once
  void tick(double now);          // 40 times a second, and at once when something came
  // Every packet of the receiver goes to `out` as it comes, on the thread, while it is wanted (set); and ten times a second that
  // its transmitter is not heard, for as long as it is not. {}: no more (none after this returns)
  void pass_on(std::function<void(const RcChannels &)> out);

private:
  std::mutex _m; // (all below but the thread)
  std::condition_variable _wake;
  bool _on = false, _steers = false, _end = false;
  CrsfSerial _port;
  StickNav _sticks;
  State _state;
  double _nav_at = 0;
  std::function<void(const RcChannels &)> _out;
  double _said_lost = 0; // (steady_s) to _out
  std::thread _thread; // (last: it uses the others)
};

} // namespace fpv
