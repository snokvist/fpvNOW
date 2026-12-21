// SPDX-License-Identifier: GPL-2.0-only
// The screen: a plain Wayland window, EGL + OpenGL ES 3, the picture at 4:3 in it. Each field is drawn as soon as it
// is in, and the compositor says when it went up (wp_presentation): the latency figures come from there.
//   vsync false: eglSwapInterval 0, no wait for the compositor's frame callback (the newest buffer goes up at its
//                next refresh), and the tearing hint (wp_tearing_control: async) where the compositor offers it
//   vsync true:  eglSwapInterval 1, as an ordinary player does
#pragma once
#include <cstdint>
#include <functional>
#include <string>

namespace fpv {

struct Field;

struct Shown { // one field on the screen
  uint64_t seq;
  double t_first, t_last, t_decoded, t_swapped; // system clock, s
  double t_presented;                           // system clock, s; 0: discarded (never on the screen); -1: just
                                                // swapped (each present is reported then, and again by the compositor)
  bool vsync;                                   // the compositor's flags: it went up at a refresh (else torn in)
  bool zero_copy;                               // ... the display took the buffer as it is (direct scanout)
};

class Window {
public:
  Window(bool vsync, bool fullscreen);
  ~Window();
  std::string describe() const; // what the compositor offers
  // Runs until the window is closed or stop() is true: draws each new field from take(); shown() for each one the
  // compositor reports on
  void run(int field_fd, const std::function<bool(Field &)> &take, const std::function<bool()> &stop,
           const std::function<void(const Shown &)> &shown);

  struct Impl;

private:
  Impl *_p;
};

} // namespace fpv
