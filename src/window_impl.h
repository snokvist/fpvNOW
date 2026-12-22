// SPDX-License-Identifier: GPL-2.0-only
// The window's insides, shared by window.cpp (the picture, the OSD, the menu, the loop, what input does) and its two
// display servers: window_wayland.cpp (Wayland: the desktop, Steam Deck's Desktop Mode) and window_x11.cpp (X11:
// Steam Deck's Game Mode, whose gamescope takes X11 windows only). Wayland where WAYLAND_DISPLAY is set, else X11.
#pragma once
#include <EGL/egl.h>
#include <GLES3/gl3.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

#include "menu.h"
#include "osd.h"
#include "painter.h"
#include "window.h"

namespace fpv {

// A display server's part: the window, its input, its events, and what it says of each present
struct Host {
  virtual ~Host() = default;
  virtual EGLDisplay egl_display() = 0;
  virtual EGLSurface egl_surface(EGLDisplay ed, EGLConfig cfg) = 0; // the window's, at the Impl's w x h
  virtual void resize(int, int) {}                                 // (to the Impl's new w x h)
  virtual void set_fullscreen(bool on) = 0;
  virtual void update_pointer() {} // hidden or shown, as Impl::hide_pointer() says
  virtual void set_vsync(bool on) = 0;
  // Before a swap: field, the field's record (nullptr: no field in it); returns where the swap's time is to go in the
  // record the server reports on later (nullptr: none comes)
  virtual Shown *before_swap(bool vsync, const Shown *field) = 0;
  // Waits up to ms for the server's events (dispatched here) or, with want_field, the decoders' fd: true if a field
  // is in. Sets Impl::closed when the server is gone
  virtual bool wait(int field_fd, bool want_field, int ms) = 0;
  virtual std::string name() const = 0;   // "Wayland"
  virtual std::string offers() const = 0; // ", presentation times, tearing control"
  virtual bool presents() const = 0;      // before_swap's records come back
};

std::unique_ptr<Host> wayland_host(Window::Impl &p, bool fullscreen); // throws with no compositor
std::unique_ptr<Host> x11_host(Window::Impl &p, bool fullscreen);     // ... with no X server

struct Window::Impl {
  bool vsync, fullscreen; // fullscreen: as asked; is_fs: as the server has it
  bool is_fs = false;
  std::unique_ptr<Host> host;
  EGLDisplay ed = EGL_NO_DISPLAY;
  EGLContext ctx = EGL_NO_CONTEXT;
  EGLSurface es = EGL_NO_SURFACE;
  int w = 1280, h = 720, pend_w = 0, pend_h = 0;
  int win_w = 1280, win_h = 720; // the size to go back to from full screen
  bool closed = false;
  GLuint prog = 0, tex = 0, vao = 0;
  GLint box = -1; // (the picture's size and corner radius: rounded in the menu's preview)
  int tex_w = 0, tex_h = 0;
  // The figures as OSD characters (osd.h): their grid, its layer, and the layer's texture (as far as it was taken)
  GLuint osd_prog = 0, osd_tex = 0;
  hdz::Osd osd_grid;
  kp::OsdLayer osd_layer;
  std::shared_ptr<const kp::PictureLayer> osd_shown;
  uint64_t osd_seen = 0;
  std::unique_ptr<Painter> paint;
  const std::function<void(const Shown &)> *shown = nullptr;
  bool waiting = false; // vsync: the server has not taken the last present yet
  Settings *s = nullptr;
  std::unique_ptr<Menu> menu;
  bool dirty = false;
  const void *dragging = nullptr; // who (a seat) has the button down on the menu (its slider follows that pointer only)
  const void *clicked = nullptr;  // ... clicked on the picture last, when (ms), for a double click
  uint32_t click_ms = 0;
  double open_at = 0; // a click on the picture opens the menu then, unless a second click (full screen) came first

  // What input does (F / F11 / a double click full screen, Esc leaves it or the menu, Q quits; evdev key codes: the
  // keys' places, any layout; typed: what the key types, for a text field)
  void key(uint32_t code, bool shift, const char *typed);
  void press(const void *who, float x, float y, uint32_t ms); // the left button
  void drag(const void *who, float x);                        // ... moved while down
  void release(const void *who);                              // ... up, or its pointer gone
  void set_fullscreen(bool on);
  bool hide_pointer() const { return fullscreen && !(menu && menu->open); }
};

} // namespace fpv
