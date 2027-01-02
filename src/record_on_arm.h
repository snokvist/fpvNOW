// SPDX-License-Identifier: GPL-2.0-only
// Record on arm: REC pressed when the quad arms, and again some seconds after it disarms. A recording begun or ended by hand is left as it is.
#pragma once
#include <optional>
#include <utility>

namespace fpv {

class RecordOnArm {
public:
  static constexpr double kAfterS = 3; // it goes on for so long once the quad is disarmed (armed again by then: it just goes on)
  static constexpr double kLostS = 60; // ... and while the link is lost (the quad may still fly)

  // Often. wanted: the setting; armed: what the picked link says, none: nothing is heard of it; on: it records. True: REC is to be pressed
  bool step(bool wanted, std::optional<bool> armed, bool on, double now) {
    if (_on = on; !on)
      _ours = false; // (ended by hand, or it failed: not again before the quad is armed anew)
    if (!wanted) {
      *this = {};
      return false;
    }
    if (armed)
      _heard = now;
    if (armed.value_or(_armed && _off < 0 && now - _heard < kLostS)) { // (not heard any more: as it was last)
      _off = -1;
      if (std::exchange(_armed, true) || on)
        return false;
      return _ours = true;
    }
    if (!_armed || (!armed && !_ours && _off < 0)) // (nothing of ours to end: as it was last, until the link says that it is disarmed)
      return false;
    if (_off < 0)
      _off = armed ? now : now - kAfterS;
    if (now - _off < kAfterS)
      return false;
    _armed = false, _off = -1;
    return std::exchange(_ours, false);
  }
  // What gave the pictures ended, and the recording with it, whoever began it (Analog/Digital, an adapter gone): another one begins if the quad is still
  // armed then
  void cut() {
    if (_on || _ours) // (ours: also one begun just now)
      *this = {};
  }

private:
  bool _armed = false, _on = false, _ours = false; // (it recorded, last; the recording was begun here)
  double _heard = 0, _off = -1;       // the link's word, last; disarmed since (-1: it is not)
};

} // namespace fpv
