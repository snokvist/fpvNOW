// SPDX-License-Identifier: GPL-2.0-only
#include "window.h"

#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <linux/input-event-codes.h>
#include <poll.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include <wayland-cursor.h>
#include <wayland-egl.h>
#include <sys/mman.h>
#include <xkbcommon/xkbcommon.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <vector>

#include "../third_party/fpvdroid-extra/no_signal.h"
#include "decode.h"
#include "menu.h"
#include "osd.h"
#include "painter.h"
#include "presentation-time-client-protocol.h"
#include "tearing-control-v1-client-protocol.h"
#include "xdg-shell-client-protocol.h"

namespace fpv {

struct Window::Impl {
  bool vsync, fullscreen; // fullscreen: as asked; is_fs: as the compositor has it
  bool is_fs = false;
  wl_display *dpy = nullptr;
  wl_registry *reg = nullptr;
  wl_compositor *comp = nullptr;
  xdg_wm_base *wm = nullptr;
  // Every seat the compositor offers, each with its own pointer and keyboard (a second seat: e.g. DriftWM's agent's)
  struct Seat {
    Impl *p = nullptr;
    uint32_t name = 0; // (the registry's)
    wl_seat *seat = nullptr;
    wl_pointer *pointer = nullptr;
    wl_keyboard *keyboard = nullptr;
    wl_surface *cursor_surf = nullptr;
    xkb_keymap *keymap = nullptr; // the keyboard's layout: what a key types (the binding phrase's field)
    xkb_state *xkb = nullptr;
    uint32_t serial = 0, last_click = 0;
    bool in = false, button = false, shift = false;
    float x = 0, y = 0;
    void drop_keyboard() { // (the seat has none now)
      if (keyboard)
        wl_keyboard_get_version(keyboard) >= WL_KEYBOARD_RELEASE_SINCE_VERSION ? wl_keyboard_release(keyboard) : wl_keyboard_destroy(keyboard);
      xkb_state_unref(xkb), xkb_keymap_unref(keymap);
      keyboard = nullptr, xkb = nullptr, keymap = nullptr, shift = false;
    }
    void drop_pointer() {
      if (pointer)
        wl_pointer_get_version(pointer) >= WL_POINTER_RELEASE_SINCE_VERSION ? wl_pointer_release(pointer) : wl_pointer_destroy(pointer);
      pointer = nullptr, in = false, button = false;
    }
    ~Seat() {
      drop_keyboard(), drop_pointer();
      if (cursor_surf)
        wl_surface_destroy(cursor_surf);
      wl_seat_get_version(seat) >= WL_SEAT_RELEASE_SINCE_VERSION ? wl_seat_release(seat) : wl_seat_destroy(seat);
    }
  };
  std::vector<std::unique_ptr<Seat>> seats;
  wp_presentation *pres = nullptr;
  wp_tearing_control_manager_v1 *tearing = nullptr;
  clockid_t pclock = CLOCK_MONOTONIC;
  wl_surface *surf = nullptr;
  xdg_surface *xs = nullptr;
  xdg_toplevel *top = nullptr;
  wp_tearing_control_v1 *tear = nullptr;
  wl_egl_window *ew = nullptr;
  EGLDisplay ed = EGL_NO_DISPLAY;
  EGLContext ctx = EGL_NO_CONTEXT;
  EGLSurface es = EGL_NO_SURFACE;
  int w = 1280, h = 720, pend_w = 0, pend_h = 0;
  int win_w = 1280, win_h = 720; // the size to go back to from full screen
  bool configured = false, closed = false;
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
  bool waiting = false; // vsync: the frame callback of the last present has not come yet
  Settings *s = nullptr;
  std::unique_ptr<Menu> menu;
  wl_shm *shm = nullptr;
  wl_cursor_theme *cursor_theme = nullptr;
  bool dirty = false;
  xkb_context *xkb = nullptr;
  Seat *dragging = nullptr; // the seat whose button is down on the menu (its slider follows that seat's pointer only)
  double open_at = 0; // a click on the picture opens the menu then, unless a second click (full screen) came first

  void set_fullscreen(bool on) {
    fullscreen = on;
    if (on) {
      win_w = w, win_h = h;
      xdg_toplevel_set_fullscreen(top, nullptr);
    } else {
      xdg_toplevel_unset_fullscreen(top);
    }
    update_pointer();
  }
  void hint_tearing() { // (where the compositor offers it)
    if (tear)
      wp_tearing_control_v1_set_presentation_hint(tear, vsync ? WP_TEARING_CONTROL_V1_PRESENTATION_HINT_VSYNC
                                                              : WP_TEARING_CONTROL_V1_PRESENTATION_HINT_ASYNC);
  }
  // The pointer: hidden over the picture at full screen, shown with the menu open
  void update_pointer() {
    for (auto &s : seats)
      update_pointer(*s);
  }
  void update_pointer(Seat &s) {
    if (!s.pointer || !s.in)
      return;
    if (fullscreen && !(menu && menu->open)) {
      wl_pointer_set_cursor(s.pointer, s.serial, nullptr, 0, 0);
      return;
    }
    wl_cursor *c = cursor_theme ? wl_cursor_theme_get_cursor(cursor_theme, "default") : nullptr;
    if (!c && cursor_theme)
      c = wl_cursor_theme_get_cursor(cursor_theme, "left_ptr");
    if (!c)
      return;
    if (!s.cursor_surf)
      s.cursor_surf = wl_compositor_create_surface(comp);
    wl_cursor_image *img = c->images[0];
    wl_pointer_set_cursor(s.pointer, s.serial, s.cursor_surf, static_cast<int32_t>(img->hotspot_x), static_cast<int32_t>(img->hotspot_y));
    wl_surface_attach(s.cursor_surf, wl_cursor_image_get_buffer(img), 0, 0);
    wl_surface_damage(s.cursor_surf, 0, 0, static_cast<int32_t>(img->width), static_cast<int32_t>(img->height));
    wl_surface_commit(s.cursor_surf);
  }
};

namespace {

using Impl = Window::Impl;
using Seat = Impl::Seat;

struct Pending { // a present the compositor will report on
  Impl *w;
  Shown s;
};

// ---- the compositor's globals, the toplevel, presentation feedback

void on_global(void *d, wl_registry *r, uint32_t name, const char *iface, uint32_t ver);
void on_global_remove(void *d, wl_registry *, uint32_t name);
const wl_registry_listener kReg = {on_global, on_global_remove};

const xdg_wm_base_listener kWm = {+[](void *, xdg_wm_base *wm, uint32_t serial) { xdg_wm_base_pong(wm, serial); }};

const xdg_surface_listener kXs = {+[](void *d, xdg_surface *xs, uint32_t serial) {
  xdg_surface_ack_configure(xs, serial);
  static_cast<Impl *>(d)->configured = true;
}};

const xdg_toplevel_listener kTop = {
    +[](void *d, xdg_toplevel *, int32_t w, int32_t h, wl_array *states) {
      auto *p = static_cast<Impl *>(d);
      p->is_fs = false;
      for (auto *s = static_cast<uint32_t *>(states->data); reinterpret_cast<char *>(s) < static_cast<char *>(states->data) + states->size; s++)
        p->is_fs |= *s == XDG_TOPLEVEL_STATE_FULLSCREEN;
      if (w > 0 && h > 0)
        p->pend_w = w, p->pend_h = h;
      else // (the compositor leaves the size to us: back to the window's own)
        p->pend_w = p->win_w, p->pend_h = p->win_h;
    },
    +[](void *d, xdg_toplevel *) { static_cast<Impl *>(d)->closed = true; },
    +[](void *, xdg_toplevel *, int32_t, int32_t) {},
    +[](void *, xdg_toplevel *, wl_array *) {}};

const wp_presentation_listener kPres = {
    +[](void *d, wp_presentation *, uint32_t clk) { static_cast<Impl *>(d)->pclock = static_cast<clockid_t>(clk); }};

double clock_s(clockid_t c) {
  timespec ts;
  clock_gettime(c, &ts);
  return static_cast<double>(ts.tv_sec) + 1e-9 * static_cast<double>(ts.tv_nsec);
}

void fb_sync_output(void *, struct wp_presentation_feedback *, wl_output *) {}
void fb_presented(void *d, struct wp_presentation_feedback *fb, uint32_t sec_hi, uint32_t sec_lo, uint32_t nsec, uint32_t,
                  uint32_t, uint32_t, uint32_t flags) {
  auto *q = static_cast<Pending *>(d);
  // the compositor's clock to the system clock (the capture times'), by their offset now
  const double t = (static_cast<double>((static_cast<uint64_t>(sec_hi) << 32) | sec_lo) + 1e-9 * nsec);
  q->s.t_presented = t + (now_s() - clock_s(q->w->pclock));
  q->s.vsync = flags & WP_PRESENTATION_FEEDBACK_KIND_VSYNC;
  q->s.zero_copy = flags & WP_PRESENTATION_FEEDBACK_KIND_ZERO_COPY;
  if (q->w->shown && *q->w->shown)
    (*q->w->shown)(q->s);
  wp_presentation_feedback_destroy(fb);
  delete q;
}
void fb_discarded(void *d, struct wp_presentation_feedback *fb) {
  auto *q = static_cast<Pending *>(d);
  q->s.t_presented = 0;
  if (q->w->shown && *q->w->shown)
    (*q->w->shown)(q->s);
  wp_presentation_feedback_destroy(fb);
  delete q;
}
const wp_presentation_feedback_listener kFb = {fb_sync_output, fb_presented, fb_discarded};

const wl_callback_listener kFrame = {+[](void *d, wl_callback *cb, uint32_t) {
  static_cast<Impl *>(d)->waiting = false;
  wl_callback_destroy(cb);
}};

// ---- input: F / F11 / a double click full screen, Esc leaves it (or the menu), Q quits (evdev key codes: the keys' places, any layout)

const wl_keyboard_listener kKeyboard = {
    +[](void *d, wl_keyboard *, uint32_t format, int32_t fd, uint32_t size) {
      auto *s = static_cast<Seat *>(d);
      void *map = format == WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1 && s->p->xkb ? mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd, 0) : MAP_FAILED;
      close(fd);
      if (map == MAP_FAILED)
        return;
      xkb_keymap *km = xkb_keymap_new_from_buffer(s->p->xkb, static_cast<const char *>(map), strnlen(static_cast<const char *>(map), size),
                                                  XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS);
      munmap(map, size);
      if (!km)
        return;
      xkb_state_unref(s->xkb), xkb_keymap_unref(s->keymap);
      s->keymap = km, s->xkb = xkb_state_new(km);
    },
    +[](void *, wl_keyboard *, uint32_t, wl_surface *, wl_array *) {},
    +[](void *, wl_keyboard *, uint32_t, wl_surface *) {},
    +[](void *d, wl_keyboard *, uint32_t, uint32_t, uint32_t key, uint32_t state) {
      auto *s = static_cast<Seat *>(d);
      auto *p = s->p;
      if (state != WL_KEYBOARD_KEY_STATE_PRESSED)
        return;
      p->dirty = true;
      char typed[16] = {0}; // (what the key types in the layout, for a text field)
      if (s->xkb)
        xkb_state_key_get_utf8(s->xkb, key + 8, typed, sizeof typed);
      if (p->menu->key(key, s->shift, typed)) { // (the menu's keys first, while it is open)
        p->update_pointer();
        return;
      }
      if (key == KEY_Q)
        p->closed = true;
      else if (key == KEY_F || key == KEY_F11)
        p->set_fullscreen(!p->is_fs);
      else if (key == KEY_ESC && p->is_fs)
        p->set_fullscreen(false);
      else if (key == KEY_M || key == KEY_ENTER || key == KEY_SPACE) {
        p->menu->open = !p->menu->open;
        p->update_pointer();
      }
    },
    +[](void *d, wl_keyboard *, uint32_t, uint32_t depressed, uint32_t latched, uint32_t locked, uint32_t group) {
      auto *s = static_cast<Seat *>(d);
      s->shift = depressed & 1; // (Shift: the first modifier in every usual keymap)
      if (s->xkb)
        xkb_state_update_mask(s->xkb, depressed, latched, locked, 0, 0, group);
    },
    +[](void *, wl_keyboard *, int32_t, int32_t) {}};

const wl_pointer_listener kPointer = {
    +[](void *d, wl_pointer *, uint32_t serial, wl_surface *, wl_fixed_t x, wl_fixed_t y) {
      auto *s = static_cast<Seat *>(d);
      s->serial = serial, s->in = true;
      s->x = static_cast<float>(wl_fixed_to_double(x)), s->y = static_cast<float>(wl_fixed_to_double(y));
      s->p->update_pointer(*s);
    },
    +[](void *d, wl_pointer *, uint32_t, wl_surface *) { static_cast<Seat *>(d)->in = false; },
    +[](void *d, wl_pointer *, uint32_t, wl_fixed_t x, wl_fixed_t y) {
      auto *s = static_cast<Seat *>(d);
      s->x = static_cast<float>(wl_fixed_to_double(x)), s->y = static_cast<float>(wl_fixed_to_double(y));
      if (s->button && s->p->dragging == s && s->p->menu->open) {
        s->p->menu->drag(s->x);
        s->p->dirty = true;
      }
    },
    +[](void *d, wl_pointer *, uint32_t, uint32_t time, uint32_t button, uint32_t state) {
      auto *s = static_cast<Seat *>(d);
      auto *p = s->p;
      if (button != BTN_LEFT)
        return;
      p->dirty = true;
      if (state != WL_POINTER_BUTTON_STATE_PRESSED) {
        s->button = false;
        if (p->dragging == s)
          p->dragging = nullptr, p->menu->release();
        return;
      }
      s->button = true;
      if (p->menu->open) {
        p->dragging = s;
        p->menu->press(s->x, s->y);
        p->update_pointer();
        return;
      }
      // over the picture: one click opens the menu (fpvDROID's tap), two toggle full screen
      if (s->last_click && time - s->last_click < 400) {
        p->set_fullscreen(!p->is_fs);
        s->last_click = 0, p->open_at = 0;
      } else {
        s->last_click = time, p->open_at = now_s() + 0.4;
      }
    },
    +[](void *, wl_pointer *, uint32_t, uint32_t, wl_fixed_t) {},
    +[](void *, wl_pointer *) {},
    +[](void *, wl_pointer *, uint32_t) {},
    +[](void *, wl_pointer *, uint32_t, uint32_t) {},
    +[](void *, wl_pointer *, uint32_t, int32_t) {},
    +[](void *, wl_pointer *, uint32_t, int32_t) {},
    +[](void *, wl_pointer *, uint32_t, uint32_t) {}};

const wl_seat_listener kSeat = {
    +[](void *d, wl_seat *seat, uint32_t caps) {
      auto *s = static_cast<Seat *>(d);
      if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !s->keyboard) {
        s->keyboard = wl_seat_get_keyboard(seat);
        wl_keyboard_add_listener(s->keyboard, &kKeyboard, s);
      } else if (!(caps & WL_SEAT_CAPABILITY_KEYBOARD)) { // (unplugged: a new one when it is back)
        s->drop_keyboard();
      }
      if ((caps & WL_SEAT_CAPABILITY_POINTER) && !s->pointer) {
        s->pointer = wl_seat_get_pointer(seat);
        wl_pointer_add_listener(s->pointer, &kPointer, s);
      } else if (!(caps & WL_SEAT_CAPABILITY_POINTER)) {
        if (s->p->dragging == s)
          s->p->dragging = nullptr, s->p->menu->release();
        s->drop_pointer();
      }
    },
    +[](void *, wl_seat *, const char *) {}};

void on_global(void *d, wl_registry *r, uint32_t name, const char *iface, uint32_t ver) {
  auto *p = static_cast<Impl *>(d);
  if (!strcmp(iface, wl_compositor_interface.name))
    p->comp = static_cast<wl_compositor *>(wl_registry_bind(r, name, &wl_compositor_interface, 4));
  else if (!strcmp(iface, xdg_wm_base_interface.name))
    p->wm = static_cast<xdg_wm_base *>(wl_registry_bind(r, name, &xdg_wm_base_interface, 1));
  else if (!strcmp(iface, wl_seat_interface.name)) {
    auto &s = *p->seats.emplace_back(std::make_unique<Seat>());
    s.p = p, s.name = name;
    s.seat = static_cast<wl_seat *>(wl_registry_bind(r, name, &wl_seat_interface, std::min(ver, 5u)));
    wl_seat_add_listener(s.seat, &kSeat, &s);
  } else if (!strcmp(iface, wl_shm_interface.name))
    p->shm = static_cast<wl_shm *>(wl_registry_bind(r, name, &wl_shm_interface, 1));
  else if (!strcmp(iface, wp_presentation_interface.name))
    p->pres = static_cast<wp_presentation *>(wl_registry_bind(r, name, &wp_presentation_interface, 1));
  else if (!strcmp(iface, wp_tearing_control_manager_v1_interface.name))
    p->tearing = static_cast<wp_tearing_control_manager_v1 *>(wl_registry_bind(r, name, &wp_tearing_control_manager_v1_interface, 1));
}

void on_global_remove(void *d, wl_registry *, uint32_t name) { // (a seat gone)
  auto *p = static_cast<Impl *>(d);
  std::erase_if(p->seats, [p, name](const std::unique_ptr<Seat> &s) {
    if (s->name != name)
      return false;
    if (p->dragging == s.get())
      p->dragging = nullptr, p->menu->release();
    return true;
  });
}

// A row's colour in the line-quality strip, from its noise over carrier (LineQuality: kNone unknown): as wsdr-studio's
// strip, red at 5 dB S/N and below, through yellow at 9, green from 13 up; grey unknown. Muted and half see-through,
// so that it does not draw the eye from the picture
Rgba quality_colour(float q) {
  if (!(q > 0) || q >= 100)
    return {70 / 255.f, 70 / 255.f, 70 / 255.f, 0.5f};
  const float t = std::clamp((-10.f * std::log10(q) - 5.f) / 8.f, 0.f, 1.f);
  return {0.2f + 0.45f * std::min(1.f, 2 - 2 * t), 0.2f + 0.45f * std::min(1.f, 2 * t), 0.2f, 0.55f};
}

} // namespace

Window::Window(Settings &s, MenuActions actions, bool fullscreen) : _p(new Impl) {
  Impl &p = *_p;
  p.vsync = s.vsync, p.fullscreen = fullscreen, p.s = &s;
  actions.fullscreen = [&p] { p.set_fullscreen(!p.is_fs); };
  p.menu = std::make_unique<Menu>(s, std::move(actions));
  p.dpy = wl_display_connect(nullptr);
  if (!p.dpy)
    throw std::runtime_error("no Wayland display (WAYLAND_DISPLAY)");
  p.xkb = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
  p.reg = wl_display_get_registry(p.dpy);
  wl_registry_add_listener(p.reg, &kReg, &p);
  wl_display_roundtrip(p.dpy);
  if (!p.comp || !p.wm)
    throw std::runtime_error("the compositor has no wl_compositor / xdg_wm_base");
  xdg_wm_base_add_listener(p.wm, &kWm, &p);
  if (p.pres)
    wp_presentation_add_listener(p.pres, &kPres, &p);
  p.surf = wl_compositor_create_surface(p.comp);
  p.xs = xdg_wm_base_get_xdg_surface(p.wm, p.surf);
  xdg_surface_add_listener(p.xs, &kXs, &p);
  p.top = xdg_surface_get_toplevel(p.xs);
  xdg_toplevel_add_listener(p.top, &kTop, &p);
  xdg_toplevel_set_title(p.top, "fpvNOW");
  xdg_toplevel_set_app_id(p.top, "fpvnow");
  if (fullscreen)
    xdg_toplevel_set_fullscreen(p.top, nullptr);
  if (p.tearing) {
    p.tear = wp_tearing_control_manager_v1_get_tearing_control(p.tearing, p.surf);
    p.hint_tearing();
  }
  if (p.shm) {
    p.cursor_theme = wl_cursor_theme_load(nullptr, 24, p.shm);
  }
  wl_surface_commit(p.surf);
  while (!p.configured && wl_display_dispatch(p.dpy) >= 0) {
  }
  if (p.pend_w > 0)
    p.w = p.pend_w, p.h = p.pend_h;

  p.ed = eglGetDisplay(reinterpret_cast<EGLNativeDisplayType>(p.dpy));
  if (!eglInitialize(p.ed, nullptr, nullptr) || !eglBindAPI(EGL_OPENGL_ES_API))
    throw std::runtime_error("EGL: no display");
  const EGLint cfg_attr[] = {EGL_SURFACE_TYPE, EGL_WINDOW_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8,
                             EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_NONE};
  EGLConfig cfg;
  EGLint n = 0;
  if (!eglChooseConfig(p.ed, cfg_attr, &cfg, 1, &n) || n < 1)
    throw std::runtime_error("EGL: no OpenGL ES 3 config");
  const EGLint ctx_attr[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_NONE};
  p.ctx = eglCreateContext(p.ed, cfg, EGL_NO_CONTEXT, ctx_attr);
  p.ew = wl_egl_window_create(p.surf, p.w, p.h);
  p.es = eglCreateWindowSurface(p.ed, cfg, reinterpret_cast<EGLNativeWindowType>(p.ew), nullptr);
  if (p.ctx == EGL_NO_CONTEXT || p.es == EGL_NO_SURFACE || !eglMakeCurrent(p.ed, p.es, p.es, p.ctx))
    throw std::runtime_error("EGL: no context / surface");
  // Never blocked in the swap: vsync is paced here, by the compositor's frame callback (as a player is), so that the
  // loop goes on (and ends) when the compositor draws nothing (a screen that is off)
  eglSwapInterval(p.ed, 0);

  const char *vs = "#version 300 es\n"
                   "out vec2 uv;\n"
                   "void main() { vec2 c = vec2(float(gl_VertexID & 1), float(gl_VertexID >> 1));\n"
                   "  uv = vec2(c.x, 1.0 - c.y); gl_Position = vec4(c * 2.0 - 1.0, 0.0, 1.0); }\n";
  const char *fs = "#version 300 es\n"
                   "precision mediump float;\n"
                   "in vec2 uv; uniform sampler2D pic; uniform vec3 box; out vec4 o;\n" // box: w, h (px), corner radius
                   "void main() { vec2 q = abs((uv - 0.5) * box.xy) - (0.5 * box.xy - box.z);\n"
                   "  float d = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - box.z;\n" // (inside: < 0, whole)
                   "  o = vec4(texture(pic, uv).rgb, 1.0) * clamp(0.5 - d, 0.0, 1.0); }\n";
  // The OSD's layer (the goggles' 1280 x 720, a font pixel a texel; each clear or opaque) smoothed to the screen: its
  // outline where the bilinear coverage crosses a half, taken at four points in each screen pixel (anti-aliased at
  // any size, rounded where the font steps), coloured as the layer is there
  const char *osd_fs = "#version 300 es\n"
                       "precision highp float;\n"
                       "in vec2 uv; uniform sampler2D pic; out vec4 o;\n"
                       "void main() { vec2 dx = dFdx(uv) * 0.25, dy = dFdy(uv) * 0.25;\n"
                       "  float a = 0.0; vec3 c = vec3(0.0);\n"
                       "  for (int i = 0; i < 4; i++) {\n"
                       "    vec4 s = texture(pic, uv + (float(i & 1) * 2.0 - 1.0) * dx + (float(i >> 1) * 2.0 - 1.0) * dy);\n"
                       "    float k = smoothstep(0.4, 0.6, s.a); a += k; c += k * s.rgb / max(s.a, 1e-3); }\n"
                       "  a *= 0.25; o = vec4(c * 0.25, a); }\n";
  const auto program = [&](const char *frag) { return link_program(vs, frag); };
  const auto texture = [](GLint filter) {
    GLuint t = 0;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return t;
  };
  p.prog = program(fs);
  p.box = glGetUniformLocation(p.prog, "box");
  p.osd_prog = program(osd_fs);
  glGenVertexArrays(1, &p.vao);
  p.tex = texture(GL_LINEAR);
  p.osd_tex = texture(GL_LINEAR);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1280, 720, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr); // (the OSD layer's size)
  p.paint = std::make_unique<Painter>();
}

Window::~Window() {
  Impl &p = *_p;
  p.paint.reset();
  eglMakeCurrent(p.ed, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
  eglDestroySurface(p.ed, p.es);
  eglDestroyContext(p.ed, p.ctx);
  eglTerminate(p.ed);
  wl_egl_window_destroy(p.ew);
  if (p.tear)
    wp_tearing_control_v1_destroy(p.tear);
  p.seats.clear();
  if (p.cursor_theme)
    wl_cursor_theme_destroy(p.cursor_theme);
  xdg_toplevel_destroy(p.top);
  xdg_surface_destroy(p.xs);
  wl_surface_destroy(p.surf);
  wl_display_disconnect(p.dpy);
  xkb_context_unref(p.xkb);
  delete _p;
}

void Window::show_menu(int tab) {
  _p->menu->show(tab);
  _p->update_pointer();
}

std::string Window::describe() const {
  std::string s = "Wayland, OpenGL ES ";
  s += reinterpret_cast<const char *>(glGetString(GL_VERSION));
  s += _p->pres ? ", presentation times" : ", NO presentation times";
  s += _p->tearing ? ", tearing control" : ", no tearing control";
  s += _p->vsync ? ", vsync" : ", no vsync";
  return s;
}

namespace {

// The sticks, the status line and the strip over a window w wide whose picture is at (px, py, pw, ph) (the figures:
// OSD characters, osd.h)
void lay_out(Painter &pt, const Overlay &ov, const std::vector<float> *q, int w, int px, int py, int pw, int ph, int em_px,
             int small_px) {
  const float em = static_cast<float>(em_px);
  const float m = std::round(em * 0.9f);
  const Rgba shade{skin::kPanel.r, skin::kPanel.g, skin::kPanel.b, 0.6f};
  if (ov.sticks[0] >= 0) { // its sticks: two gimbals side by side at the picture's foot
    const float g = std::round(em * 3.6f), gap = em, dot = std::round(em * 0.7f);
    const float y = static_cast<float>(py + ph) - m - g, x0 = static_cast<float>(px) + static_cast<float>(pw) / 2 - g - gap / 2;
    const auto gimbal = [&](float x, int across, int up) {
      pt.rect(x, y, g, g, shade, em * 0.5f);
      pt.outline(x, y, g, g, skin::kStroke, em * 0.5f, std::max(1.f, em / 12));
      const float u = std::clamp(static_cast<float>(across) / 1023.f, 0.f, 1.f), v = std::clamp(static_cast<float>(up) / 1023.f, 0.f, 1.f);
      pt.rect(x + u * (g - dot), y + (1 - v) * (g - dot), dot, dot, skin::kText, dot / 2);
    };
    gimbal(x0, ov.sticks[3], ov.sticks[2]);
    gimbal(x0 + g + gap, ov.sticks[0], ov.sticks[1]);
  }
  if (!ov.status.empty()) { // the wordmark, then what is to be said
    const float small = static_cast<float>(small_px), sp = std::round(small * 0.32f);
    const float y = m + em;
    const float ww = pt.width("fpvNOW", small_px, sp), sw = pt.width(ov.status, em_px);
    if (m + ww + em + sw > static_cast<float>(px) || py > 0) // (over the picture: on a shade)
      pt.rect(m * 0.5f, y - em * 1.1f, ww + em + sw + m, em * 1.55f, shade);
    pt.text(m, y, "fpvNOW", small_px, skin::kText3, sp);
    pt.text(m + ww + em, y, ov.status, em_px, skin::kText2);
  }
  if (q && !q->empty()) { // each row's quality beside the picture's right edge (over it where there is no bar)
    const float sw = std::max(3.f, std::round(em * 0.3f));
    const float x = static_cast<float>(px + pw) + (static_cast<float>(w - px - pw) >= sw ? 0.f : -sw);
    const float rh = static_cast<float>(ph) / static_cast<float>(q->size());
    for (size_t r = 0; r < q->size();) { // (runs of one colour, one rectangle)
      const Rgba c = quality_colour((*q)[r]);
      size_t e = r + 1;
      while (e < q->size() && quality_colour((*q)[e]) == c)
        e++;
      pt.rect(x, static_cast<float>(py) + rh * static_cast<float>(r), sw, rh * static_cast<float>(e - r), c);
      r = e;
    }
  }
}

} // namespace

void Window::run(int field_fd, const std::function<bool(Field &)> &take, const std::function<bool()> &stop,
                 const std::function<void(const Shown &)> &shown, const std::function<Overlay()> &overlay) {
  Impl &p = *_p;
  p.shown = &shown;
  Field f;
  Overlay ov;
  bool have_field = false, card = false, full_upload = true, dirty = true;
  double last_field = 0, next_overlay = 0, next_figures = 0, last_draw = 0;
  std::vector<uint8_t> card_px;
  std::string card_words;
  const int wfd = wl_display_get_fd(p.dpy);

  // One frame: the picture (the field, or the card), the strip and the figures; with the field's record for shown()
  const auto draw = [&](bool field) {
    if (p.pend_w > 0 && (p.pend_w != p.w || p.pend_h != p.h)) {
      p.w = p.pend_w, p.h = p.pend_h;
      wl_egl_window_resize(p.ew, p.w, p.h, 0, 0);
    }
    // the camera's shape (4:3 or 16:9), as large as fits, black beside it
    const int aw = p.s->wide ? 16 : 4, ah = p.s->wide ? 9 : 3;
    int pw = p.w, ph = p.h;
    if (pw * ah > ph * aw)
      pw = ph * aw / ah;
    else
      ph = pw * ah / aw;
    const int px = (p.w - pw) / 2, py = (p.h - ph) / 2;
    // the picture texture into (x, y, w, h), window pixels from the top
    // a texture into (x, y, w, h) by a program; blend: premultiplied over what is there
    const auto quad = [&](GLuint prog, GLuint tex, float x, float y, float w, float h, bool blend) {
      glViewport(static_cast<int>(x), p.h - static_cast<int>(y + h), static_cast<int>(w), static_cast<int>(h));
      glUseProgram(prog);
      glActiveTexture(GL_TEXTURE0);
      glBindTexture(GL_TEXTURE_2D, tex);
      glBindVertexArray(p.vao);
      if (blend) {
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
      }
      glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
      glDisable(GL_BLEND);
    };
    const auto picture = [&](float x, float y, float w, float h, float radius) { // (rounded: the corners show the menu)
      glUseProgram(p.prog);
      glUniform3f(p.box, w, h, radius);
      quad(p.prog, p.tex, x, y, w, h, radius > 0);
    };
    glViewport(0, 0, p.w, p.h);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE); // (the window stays opaque: blending keeps its alpha at 1)
    p.menu->fullscreen = p.is_fs;
    if (p.menu->open) { // the menu, the picture small in its preview
      const Rect pv = p.menu->draw(*p.paint, p.w, p.h, ov.menu);
      p.paint->draw(p.w, p.h);
      if (have_field || card)
        picture(pv.x, pv.y, pv.w, pv.h, p.menu->preview_radius());
      p.menu->over(*p.paint, ov.menu);
      p.paint->draw(p.w, p.h);
    } else {
      if (have_field || card)
        picture(static_cast<float>(px), static_cast<float>(py), static_cast<float>(pw), static_cast<float>(ph), 0);
      // fpvDROID's sizes by a dp that fits its 470 dp menu to the window: the status line 12.5 sp, labels 11
      const float dp = std::clamp(static_cast<float>(p.h) / 560.f, 0.8f, 3.f);
      lay_out(*p.paint, ov, card ? nullptr : &f.q, p.w, px, py, pw, ph, static_cast<int>(std::lround(12.5f * dp)),
              static_cast<int>(std::lround(11 * dp)));
      p.paint->draw(p.w, p.h);
      { // the figures as OSD characters, over the screen's 16:9 middle (the goggles' screen), last: over the strip
        constexpr int kW = 1280, kH = 720; // (the layer: the goggles' screen, smoothed to this one by the shader)
        const int sw = std::min(p.w, p.h * 16 / 9), sh = sw * 9 / 16;
        if (auto layer = p.osd_layer.update(osd::painter(), p.osd_grid, kW, kH)) {
          glBindTexture(GL_TEXTURE_2D, p.osd_tex);
          if (layer != p.osd_shown) // (a new layer: all of it)
            p.osd_shown = layer, p.osd_seen = 0;
          layer->changes(p.osd_seen, [&](int lo, int hi, const uint8_t *px) {
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, lo, kW, hi - lo, GL_RGBA, GL_UNSIGNED_BYTE, px);
          });
          quad(p.osd_prog, p.osd_tex, static_cast<float>(p.w - sw) / 2, static_cast<float>(p.h - sh) / 2, static_cast<float>(sw),
               static_cast<float>(sh), true);
        }
      }
    }
    if (p.vsync) {
      wl_callback_add_listener(wl_surface_frame(p.surf), &kFrame, &p);
      p.waiting = true;
    }
    Pending *q = nullptr;
    if (field && p.pres) {
      q = new Pending{&p, {f.seq, f.t_first, f.t_last, f.t_decoded, 0, 0, false, false}};
      wp_presentation_feedback_add_listener(wp_presentation_feedback(p.pres, p.surf), &kFb, q);
    }
    eglSwapBuffers(p.ed, p.es);
    const double t_swapped = now_s();
    last_draw = t_swapped, dirty = false;
    if (field) { // (the swap's own record: t_presented -1; the compositor's comes later)
      shown(Shown{f.seq, f.t_first, f.t_last, f.t_decoded, t_swapped, -1, false, false});
      if (q)
        q->s.t_swapped = t_swapped;
    }
  };

  while (!p.closed && !stop()) {
    // Wayland's events, then the decoders' fd: wait for either
    while (wl_display_prepare_read(p.dpy) != 0)
      wl_display_dispatch_pending(p.dpy);
    wl_display_flush(p.dpy);
    // (vsync: the decoders' fd only once the compositor has taken the last present; their newest field waits)
    pollfd fds[2] = {{wfd, POLLIN, 0}, {field_fd, POLLIN, 0}};
    const bool can_draw = !(p.vsync && p.waiting);
    const int wait_ms = static_cast<int>(std::clamp(std::ceil((next_overlay - now_s()) * 1e3), 0.0, 50.0)); // (the figures' tick too)
    if (poll(fds, can_draw ? 2 : 1, wait_ms) > 0 && (fds[0].revents & POLLIN))
      wl_display_read_events(p.dpy);
    else
      wl_display_cancel_read(p.dpy);
    if (wl_display_dispatch_pending(p.dpy) < 0 || (fds[0].revents & (POLLHUP | POLLERR))) { // (the compositor is gone)
      p.closed = true;
      break;
    }
    const double now = now_s();
    if (p.s->vsync != p.vsync) { // (the menu's Vsync switch)
      p.vsync = p.s->vsync, p.waiting = false;
      p.hint_tearing();
    }
    if (p.open_at > 0 && now >= p.open_at) { // (one click on the picture, no second: the menu)
      p.open_at = 0, p.menu->open = true;
      p.update_pointer();
      dirty = true;
    }
    const bool input = p.dirty; // (a click or a key: drawn at once)
    if (p.dirty)
      p.dirty = false, dirty = true;
    if (now >= next_overlay) {
      // On a steady grid: the sticks 40 a second (packets come at up to 250 Hz), the figures every fourth tick
      const double step = ov.sticks[0] >= 0 ? 0.025 : 0.1;
      next_overlay = next_overlay + step > now ? next_overlay + step : now + step;
      Overlay o = overlay();
      if (now < next_figures - 0.005) { // (the figures: 10 a second, as a flight controller's OSD; in between only the sticks)
        const auto sticks = o.sticks;
        o = ov, o.sticks = sticks;
      } else {
        next_figures = next_figures + 0.1 > now ? next_figures + 0.1 : now + 0.1; // (on the same grid)
      }
      if (!(o == ov))
        ov = std::move(o), dirty = true;
      const hdz::Osd g = osd::grid(ov, now);
      if (std::memcmp(g.cell, p.osd_grid.cell, sizeof g.cell) != 0) // (blinking too)
        p.osd_grid = g, dirty = true;
      if (card && ov.card != card_words) // (the card names the channel: again with the new one)
        card = false;
    }
    if (p.pend_w > 0 && (p.pend_w != p.w || p.pend_h != p.h))
      dirty = true;
    if (can_draw && (fds[1].revents & POLLIN) && take(f)) {
      glBindTexture(GL_TEXTURE_2D, p.tex);
      if (f.width != p.tex_w || f.height != p.tex_h) {
        p.tex_w = f.width, p.tex_h = f.height;
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, f.width, f.height, 0, GL_RGBA, GL_UNSIGNED_BYTE, f.px.data());
      } else if (full_upload) {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, f.width, f.height, GL_RGBA, GL_UNSIGNED_BYTE, f.px.data());
      } else if (f.y1 > f.y0) { // (the rows that are new: a whole field, or the strips since the last draw)
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, f.y0, f.width, f.y1 - f.y0, GL_RGBA, GL_UNSIGNED_BYTE,
                        f.px.data() + static_cast<size_t>(f.y0) * f.width * 4);
      }
      have_field = true, card = false, full_upload = false, last_field = now;
      draw(true);
      continue;
    }
    if (!card && (!have_field || now - last_field > 0.5)) { // no picture: fpvDROID's card, with the channel
      card_px.assign(720 * 576 * 4, 0);
      card_words = ov.card;
      kp::no_signal_card(card_px, 720, 576, card_words);
      glBindTexture(GL_TEXTURE_2D, p.tex);
      p.tex_w = 720, p.tex_h = 576;
      glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 720, 576, 0, GL_RGBA, GL_UNSIGNED_BYTE, card_px.data());
      card = true, have_field = false, full_upload = true, dirty = true;
    }
    // (the figures and a new size go up with the next field; without fields, by themselves)
    // (new figures wait for the next field, unless none comes: a present between two fields would hold the next one
    // back by up to a refresh where the display's refresh follows the presents)
    if (dirty && can_draw && (card || input || now - last_draw > 0.1))
      draw(false);
  }
}

} // namespace fpv
