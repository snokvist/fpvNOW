// SPDX-License-Identifier: GPL-2.0-only
// Gamepads (the Steam Deck's own controls, one on USB or Bluetooth) as keys: up and down on the D-pad, A is Enter, B is Back,
// Start is M. (Left and right are none: with the arrows they go back and select, and a thumb rolls over them.) So they do what the keyboard does, in the menu and over the picture.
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
  unsigned _held = 0; // up or down, and when it counts once more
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
