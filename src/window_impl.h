// SPDX-License-Identifier: GPL-2.0-only
// The window's insides, shared by window.cpp (the picture, the OSD, the menu, the loop, what input does) and its two
// display servers, window_wayland.cpp and window_x11.cpp, or the screen without one, window_kms.cpp.
#pragma once
#include <EGL/egl.h>
#include <GLES3/gl3.h>

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "fine_lines.h"
#include "gamepad.h"
#include "gpu_frame.h"
#include "hud.h"
#include "menu.h"
#include "osd.h"
#include "own_battery.h"
#include "stick_line_painter.h"
#include "painter.h"
#include "picture_layer.h"
#include "screen_mode.h"
#include "window.h"

namespace fpv {

// A display server's part: the window, its input, its events, and what it says of each present
struct Host {
  virtual ~Host() = default;
  virtual EGLDisplay egl_display() = 0;
  virtual EGLint visual() const { return 0; } // the EGLConfig has to have this EGL_NATIVE_VISUAL_ID (0: any)
  virtual EGLSurface egl_surface(EGLDisplay ed, EGLConfig cfg) = 0; // the window's, at the Impl's w x h
  virtual void resize() {}                                         // (to the Impl's new w x h)
  virtual void set_fullscreen(bool on) = 0;
  virtual void update_pointer() {} // (hidden over the picture at full screen)
  virtual void set_vsync(bool on) = 0;
  // What the screen and the board can show, for the menu; empty: the system's business
  virtual std::vector<ScreenMode> modes() { return {}; }
  bool modes_new = false; // (set by the host: they are other ones since; the window asks again)
  // 0 0 0: by itself; hz 0: the highest of that size. Impl's w and h are the new ones after it. False: refused, the one before stays
  virtual bool set_mode(int, int, double) { return false; }
  // Swaps, with field's record (nullptr: no field in it) for the server to report on; returns the time it was swapped
  virtual double swap(const Shown *field) = 0;
  // Waits up to ms for the server's events (dispatched here) or, with want_field, the decoders' fd: true if a field
  // is in. Sets Impl::closed when the server is gone
  virtual bool wait(int field_fd, bool want_field, int ms) = 0;
  virtual std::string about() const = 0; // "Wayland, presentation times, tearing control"
  virtual bool presents() const = 0;     // swap()'s records come back
  virtual bool strips() const { return true; } // a picture in parts is of use without vsync: a drawing of each costs little
  // The picture in a layer under the window, which is transparent there; null: none, the window draws it
  virtual bool desktop() const { return true; }
  virtual PictureLayer *layer() { return nullptr; }
  virtual void layer_show() {}                   // what done() gave last: at the next refresh, where layer_at() says
  virtual void layer_at(int, int, int, int) {}   // x, y, w, h in the window; w 0: nothing of it is to be seen
  // ... and a finished picture in its own buffer into the same layer (gpu_frame.h), of whatever format that takes: at the next refresh, its hold
  // kept until the display is done with it. The window's thread. False: not this one; s: for the report
  virtual bool layer_put(const std::shared_ptr<GpuFrame> &, const Shown &) { return false; }
};

std::unique_ptr<Host> wayland_host(Window::Impl &p, bool fullscreen); // throws with no compositor
std::unique_ptr<Host> x11_host(Window::Impl &p, bool fullscreen);     // ... with no X server
std::unique_ptr<Host> kms_host(Window::Impl &p);                      // ... with no screen, or another program on it

struct Window::Impl {
  bool vsync, fullscreen; // fullscreen: as asked; is_fs: as the server has it
  bool is_fs = false;
  bool active = false; // it has the keyboard: then a gamepad is for it
  Gamepad pad;
  int last_mode = 0; // the last run's (Settings::mode)
  std::unique_ptr<Host> host;
  EGLDisplay ed = EGL_NO_DISPLAY;
  EGLContext ctx = EGL_NO_CONTEXT;
  EGLSurface es = EGL_NO_SURFACE;
  int w = 1280, h = 720, pend_w = 0, pend_h = 0;
  bool closed = false;
  GLuint prog = 0, tex = 0, vao = 0;
  GLint box = -1; // (the picture's size and corner radius: rounded in the menu's preview)
  int tex_w = 0, tex_h = 0;
  std::unique_ptr<FineLines> fine; // (made when first asked for)
  // Digital video's picture (h265.h), drawn from the decoder's own buffer: its texture, and the buffers of the last two
  // draws, kept from the decoder while the graphics chip may still read them
  GLuint gpu_tex = 0;
  std::shared_ptr<GpuFrame> gpu, gpu_before;
  bool import(std::shared_ptr<GpuFrame> f); // false: the driver does not take it
  // The figures as OSD characters (osd.h): their grid, its layer, and the layer's texture (as far as it was taken)
  GLuint osd_prog = 0, osd_tex = 0;
  bool under = false; // the picture is in the display's layer (Host::layer): the window has a hole there
  bool unseen = false; // pictures come that neither the display nor the graphics chip takes (NV12 with no layer for it)
  bool game_told = false; // ... or a game's, said once
  int shape_w = 0, shape_h = 0; // a GpuFrame's own (0: 4:3 or 16:9)
  hdz::Osd osd_grid;
  std::vector<osd::Box> osd_boxes; // (where it has characters)
  kp::OsdLayer osd_layer;
  std::shared_ptr<const kp::PictureLayer> osd_shown;
  uint64_t osd_seen = 0;
  // What each of the last draws changed of the window, rows from the top [from, to), newest first: a buffer that was shown
  // `age` draws ago lacks only that (EGL_EXT_buffer_age), and only that is drawn again
  struct Rows {
    int from = 0, to = 1 << 30;
  };
  struct Changed {
    Rows picture, hud{0, 0}, line{0, 0}; // (all of it to begin with)
  };
  static constexpr int kAges = 6;
  std::array<Changed, kAges> changed;
  bool ages = false; // the driver says how old a buffer is
  std::unique_ptr<StickLinePainter> line; // (made when first asked for)
  std::unique_ptr<Hud> hud; // the figures as the HUD's panels instead (made when first asked for)
  std::unique_ptr<Painter> paint;
  const std::function<void(const Shown &)> *shown = nullptr;
  bool waiting = false; // vsync: the server has not taken the last present yet
  Settings *s = nullptr;
  std::unique_ptr<Menu> menu;
  std::unique_ptr<ScreenModes> screen; // (empty where the system sets them)
  bool dirty = false;
  const void *dragging = nullptr; // who (a seat) has the button down on the menu (its slider follows that pointer only)
  const void *clicked = nullptr;  // ... clicked on the picture last, when (ms), for a double click
  uint32_t click_ms = 0;
  OwnBattery battery;
  double open_at = 0; // (steady_s) a click on the picture opens the menu then, unless a second click (full screen) came first

  // What input does (F / F11 / a double click full screen, Esc leaves it or the menu, Q quits; evdev key codes: the
  // keys' places, any layout; typed: what the key types, for a text field)
  void key(uint32_t code, bool shift, const char *typed, bool by_pad = false);
  void focus(bool on);                                        // it has the keyboard now, or not
  void press(const void *who, float x, float y, uint32_t ms); // the left button
  void drag(const void *who, float x);                        // ... moved while down
  void point(float x, float y);                               // the pointer there, no button down (-1, -1: it left)
  void release(const void *who);                              // ... up, or its pointer gone
  void set_fullscreen(bool on);
};

} // namespace fpv
