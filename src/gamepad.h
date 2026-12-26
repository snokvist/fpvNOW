// SPDX-License-Identifier: GPL-2.0-only
// Gamepads (the Steam Deck's own controls, one on USB or Bluetooth) as keys: the D-pad is the arrows, A is Enter, B goes back,
// Start is M. So they do what the keyboard does, in the menu and over the picture.
#pragma once
#include <linux/input.h>

#include <vector>

namespace fpv {

// One gamepad's buttons
class PadKeys {
public:
  void event(const input_event &e, double now, std::vector<unsigned> &keys); // keys: evdev codes, added as they are pressed
  void held(double now, std::vector<unsigned> &keys);                        // ... up or down again while it is held
  void let_go() { _held = 0; }

private:
  unsigned _held = 0; // up or down, and when it counts once more
  double _again = 0;
};

class Gamepad {
public:
  Gamepad();
  ~Gamepad();
  Gamepad(const Gamepad &) = delete;
  Gamepad &operator=(const Gamepad &) = delete;
  // Often, never waits: what was pressed since the last time. active: the window has the keyboard (what is pressed meanwhile is for another)
  std::vector<unsigned> read(double now, bool active);

private:
  struct Pad {
    int fd;
    dev_t dev; // which one
    bool steam; // the one Steam makes of the controls it handles
    PadKeys keys;
  };
  void look();
  int _news = -1; // inotify: /dev/input changed
  std::vector<Pad> _pads;
};

} // namespace fpv
