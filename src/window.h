// SPDX-License-Identifier: GPL-2.0-only
// The screen: a plain Wayland window, EGL + OpenGL ES 3, laid out as fpvDROID lays out its picture with the menu
// closed: the picture at 4:3 (or 16:9) filling the height, a notice at the top left while there is something to
// say, and the figures as OSD characters (osd.h: the channel's up the bottom left, the link's up the bottom right, the
// ExpressLRS link's down the top right) or on the HUD's panels (hud.h).
// With no picture for 30 s, fpvDROID's NO SIGNAL card. With ExpressLRS on, its
// sticks at the picture's foot (two gimbals, mode 2: throttle and yaw on the left). Each field is drawn as soon as it is in, and the compositor says when it went up
// (wp_presentation): the latency figures come from there.
//   vsync false: no wait for the compositor's frame callback (the newest buffer goes up at its next refresh), and
//                the tearing hint (wp_tearing_control: async) where the compositor offers it
//   vsync true:  paced by the frame callbacks, as an ordinary player is
// A click on the picture (or M, Enter, Space) opens the menu (menu.h). Keys: R records (and ends it), F or F11 (or a double click) full screen on
// and off, Esc leaves it (or closes the menu), Q quits. The pointer is hidden over the picture at full screen.
#pragma once
#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "menu.h"
#include "settings.h"

namespace fpv {

struct Field;
class RaceLine;
class PictureLayer;

struct Shown { // one field on the screen
  uint64_t seq;
  double t_first, t_last, t_decoded, t_swapped; // system clock, s
  double t_presented;                           // system clock, s; 0: discarded (never on the screen); -1: just
                                                // swapped (each present is reported then, and again by the compositor)
  bool vsync;                                   // the compositor's flags: it went up at a refresh (else torn in)
  bool zero_copy;                               // ... the display took the buffer as it is (direct scanout)
};

struct Figure {
  std::string text;
  int level = 0; // 0 as it should be, 1 not quite (shown as it is), 2 badly off (blinks on the OSD)
  bool operator==(const Figure &) const = default;
};

// One of the HUD's panels (hud.h): the figures again, by what each is. The view leaves out what the menu leaves out
struct HudPanel {
  struct Bar {
    float full = -1; // 0..1; < 0: none
    int level = 0;
    bool operator==(const Bar &) const = default;
  };
  Figure head;       // in the line along the top (level 1: in the live orange)
  std::string time;  // ... after it: how long the quad flies, or its flight was
  Figure big;        // the figure to be read at a glance
  std::string unit;  // ... its unit
  Figure beside;     // at the big one's far side
  std::array<Bar, 2> bars;
  std::vector<std::vector<Figure>> rows; // under them; the first one the brighter
  bool empty() const { return head.text.empty() && big.text.empty() && rows.empty(); }
  bool operator==(const HudPanel &) const = default;
};

// A number at a fixed width, for the HUD: figure spaces (Latin-1's no-break space, there as wide as a digit) before it
inline std::string hud_number(const std::string &s, size_t width) {
  std::string pad;
  for (size_t i = s.size(); i < width; i++)
    pad += "\xc2\xa0";
  return pad + s;
}
inline std::string hud_number(int n, size_t width) { return hud_number(std::to_string(n), width); }

struct Overlay {
  std::string status;              // "" nothing to say
  std::vector<Figure> left, right; // the channel's, the link's; top to bottom
  std::string card;                // what the NO SIGNAL card says: the channel ("R5"), "" for NO SIGNAL
  std::vector<Figure> osd;         // the chosen ExpressLRS link's, down the top right
  std::array<int, 4> sticks{-1, -1, -1, -1}; // ... its sticks (roll, pitch, throttle, yaw: 0..1023; -1 none), at the foot
  HudPanel quad, video;            // the same figures for the HUD (Settings::hud): osd's, and left's with right's
  std::array<int, 4> lean{-1, -1, -1, -1}; // the sticks its panels lean with (as sticks; also where those are not shown)
  std::optional<Nav> nav;          // a step through the menu, from a radio's sticks
  Figure own_battery;              // this computer's own, low (own_battery.h; the window puts it here); "": nothing to say
  std::optional<bool> armed;       // what channel 5 of the picked ExpressLRS link says; none: nothing is heard of it, or none is picked
  std::string recording;           // how long it has recorded ("0:12"): with a red dot, top middle; "": it does not
  MenuState menu;
  bool operator==(const Overlay &) const = default;
};

class Window {
public:
  // s: read for the picture's shape and Vsync, and changed by the menu
  Window(Settings &s, bool fullscreen);
  ~Window();
  std::string describe() const; // what the compositor offers
  bool presentation_times() const; // the compositor says when each field went up (else shown() has the swaps only: X11)
  bool strips() const;          // pictures in parts are of use here (Host)
  bool desktop() const;         // false: a small board's screen with nothing else on it (Host)
  PictureLayer *layer() const;  // for the decoder to draw into (Host)
  void show_menu(int tab);      // the menu open on a tab
  bool closed() const;          // by its user
  // Runs until the window is closed or stop() is true (and can run again, on another source; actions: what this one's
  // menu tells of): draws each new field from take(); shown() for each one the
  // compositor reports on; overlay() for the figures, 10 times a second (40 for the sticks, while there are some)
  void run(MenuActions actions, int field_fd, const std::function<bool(Field &)> &take, const std::function<bool()> &stop,
           const std::function<void(const Shown &)> &shown, const std::function<Overlay()> &overlay,
           const RaceLine *line = nullptr); // (Settings::race_line: drawn over the picture)

  struct Impl;

private:
  Impl *_p;
};

} // namespace fpv
