// SPDX-License-Identifier: GPL-2.0-only
// The menu: fpvDROID's (MenuView.kt), drawn here with the Painter. Over a black screen: a rail on the left (the tabs,
// and at its foot the picture, small, with the status dot and headline over its top left: a click on it closes the
// menu), the chosen tab's settings on the right in a card, and the status line along the top, the whole width. It
// changes the Settings itself (and saves them) and tells its Actions which kind of thing changed; it knows nothing
// of the radio. The tabs that apply here: Channel (band, the eight channels, Scan and what it found), View, Picture,
// Signal.
// Drawn anew each frame (immediate mode): what can be clicked is noted as it is drawn and looked up on a press.
#pragma once
#include <functional>
#include <string>
#include <vector>

#include "painter.h"
#include "settings.h"

namespace fpv {

struct Found { // a signal a scan found (fpvDROID's Found)
  double mhz;
  std::string name; // its channel ("" off every channel)
  float snr_db;
  std::string std;
  bool operator==(const Found &) const = default;
};

// What the menu shows about the radio, as main has it (four times a second)
struct MenuState {
  enum class Tone { Idle, Searching, Locked } tone = Tone::Idle; // the preview's dot
  std::string headline;                // over the preview, beside the dot (not while locked)
  std::string detail;                  // the status line's words
  bool scanning = false;
  int scan_step = 0, scan_steps = 0;
  bool scanned = false;     // a scan has run since the start
  std::vector<Found> found; // the last scan's
  std::vector<std::string> stats; // the Signal tab's figures, a line each
  int gain_max = 63;
  bool operator==(const MenuState &) const = default;
};

struct MenuActions {
  std::function<void()> tune;      // Settings::channel_mhz changed
  std::function<void()> scan;      // Scan pressed
  std::function<void()> picture;   // comb, smooth lines, hold torn or vsync changed
  std::function<void()> gain;      // gain_auto or gain_db changed
  std::function<void()> fullscreen; // the full screen switch
};

struct Rect {
  float x = 0, y = 0, w = 0, h = 0;
  bool in(float px, float py) const { return px >= x && px < x + w && py >= y && py < y + h; }
};

class Menu {
public:
  Menu(Settings &s, MenuActions a) : _s(s), _a(std::move(a)) {}
  bool open = false;
  void show(int tab) { open = true, _tab = tab; } // open on a tab (0 Channel, 1 View, 2 Picture, 3 Signal)
  bool fullscreen = false; // (the window's, for the switch)
  // The menu over a w x h window; returns where the preview goes (the window draws the picture there, then over())
  Rect draw(Painter &p, int w, int h, const MenuState &st);
  void over(Painter &p, const MenuState &st); // the dot and headline over the preview
  // Pointer: press, drag (with the button down) and release, in window pixels. True: the menu took it.
  bool press(float x, float y);
  void drag(float x);
  void release();
  // Keys (evdev codes): Esc closes; Tab and Shift+Tab, or Up and Down, change the tab. True: taken.
  bool key(unsigned code, bool shift);

private:
  struct Hit {
    Rect r;
    std::function<void(float x, float y)> act;
  };
  void page_channel(Painter &p, Rect c, const MenuState &st);
  void page_view(Painter &p, Rect c);
  void page_picture(Painter &p, Rect c);
  void page_signal(Painter &p, Rect c, const MenuState &st);
  // the controls; each notes its hit
  void segmented(Painter &p, Rect r, const std::vector<std::string> &labels, int selected, std::function<void(int)> pick);
  void toggle(Painter &p, Rect r, bool on, std::function<void(bool)> set);
  float setting_row(Painter &p, Rect c, float y, const std::string &title, const std::string &detail, float control_w);
  void bars(Painter &p, float right, float bottom, float unit, int n, Rgba lit, Rgba dim);
  std::vector<std::string> wrap(Painter &p, const std::string &text, int px, float width);
  float dp(float v) const { return v * _dp; }
  int sp(float v) const { return static_cast<int>(v * _dp + 0.5f); }

  Settings &_s;
  MenuActions _a;
  int _tab = 0;
  float _dp = 1;
  Rect _preview;
  std::vector<Hit> _hits;
  std::function<void(float x)> _dragging; // the slider under the pointer, while it is held
};

int bars_for(float snr_db); // fpvDROID's: 0 none, 1..4

} // namespace fpv
