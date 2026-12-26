// SPDX-License-Identifier: GPL-2.0-only
// Gamepads (the Steam Deck's own controls, one on USB or Bluetooth) as keys: the D-pad is the arrows, A is Enter, B goes back,
// Start is M. So they do what the keyboard does, in the menu and over the picture.
#pragma once
#include <linux/input.h>

#include <string>
#include <vector>

namespace fpv {

// One gamepad's buttons
class PadKeys {
public:
  void event(const input_event &e, double now, std::vector<unsigned> &keys); // keys: evdev codes, added as they are pressed
  void held(double now, std::vector<unsigned> &keys);                        // ... up or down again while it is held

private:
  void dpad(double now, std::vector<unsigned> &keys);
  int _x = 0, _y = 0;            // the D-pad: -1, 0, 1
  bool _out = false;             // it has had its step (or none: a corner), and has not been let go since
  unsigned _step = 0, _held = 0; // that step; up or down, while it counts again, and when
  double _again = 0;
};

class Gamepad {
public:
  // (other folders: the tests)
  explicit Gamepad(std::string dev = "/dev/input/", std::string sys = "/sys/class/input/");
  ~Gamepad();
  Gamepad(const Gamepad &) = delete;
  Gamepad &operator=(const Gamepad &) = delete;
  // Often, never waits: what was pressed since the last time. active: the window has the keyboard (what is pressed meanwhile is for another)
  std::vector<unsigned> read(double now, bool active);

private:
  struct Pad {
    std::string name;
    int fd;
    bool steam; // the one Steam makes of the controls it handles
    PadKeys keys;
  };
  void look();
  std::string _dev, _sys;
  int _news = -1;    // inotify: something new in _dev
  bool _was = false; // active, the last time
  std::vector<Pad> _pads;
};

} // namespace fpv
