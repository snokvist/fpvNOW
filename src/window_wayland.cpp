// SPDX-License-Identifier: GPL-2.0-only
// The window on Wayland (window_impl.h): xdg-shell, every seat, the compositor's presentation times
// (wp_presentation) and its tearing hint (wp_tearing_control: async without vsync)
#include "window_impl.h" // (first: EGL's own header before its extensions')

#include <EGL/eglext.h>
#include <linux/input-event-codes.h>
#include <poll.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include <wayland-cursor.h>
#include <wayland-egl.h>
#include <xkbcommon/xkbcommon.h>

#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <vector>

#include "decode.h"
#include "presentation-time-client-protocol.h"
#include "tearing-control-v1-client-protocol.h"
#include "xdg-shell-client-protocol.h"

namespace fpv {

namespace {

using Impl = Window::Impl;

struct Wayland : Host {
  Impl *p;
  wl_display *dpy = nullptr;
  wl_registry *reg = nullptr;
  wl_compositor *comp = nullptr;
  xdg_wm_base *wm = nullptr;
  // Every seat the compositor offers, each with its own pointer and keyboard (a second seat: e.g. DriftWM's agent's)
  struct Seat {
    Wayland *h = nullptr;
    uint32_t name = 0; // (the registry's)
    wl_seat *seat = nullptr;
    wl_pointer *pointer = nullptr;
    wl_keyboard *keyboard = nullptr;
    wl_surface *cursor_surf = nullptr;
    xkb_keymap *keymap = nullptr; // the keyboard's layout: what a key types (the binding phrase's field)
    xkb_state *xkb = nullptr;
    uint32_t serial = 0;
    bool in = false, button = false, shift = false;
    float x = 0, y = 0;
    bool active = false; // the window has its keyboard
    void drop_keyboard() { // (the seat has none now)
      active = false;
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
  void set_active() { p->focus(std::any_of(seats.begin(), seats.end(), [](const auto &s) { return s->active; })); }
  wp_presentation *pres = nullptr;
  wp_tearing_control_manager_v1 *tearing = nullptr;
  clockid_t pclock = CLOCK_MONOTONIC;
  wl_surface *surf = nullptr;
  xdg_surface *xs = nullptr;
  xdg_toplevel *top = nullptr;
  wp_tearing_control_v1 *tear = nullptr;
  wl_egl_window *ew = nullptr;
  wl_shm *shm = nullptr;
  wl_cursor_theme *cursor_theme = nullptr;
  xkb_context *xkb = nullptr;
  bool configured = false;
  int win_w = 1280, win_h = 720; // the size to go back to from full screen

  Wayland(Impl &impl, bool fullscreen);
  ~Wayland() override;

  EGLDisplay egl_display() override { return eglGetPlatformDisplay(EGL_PLATFORM_WAYLAND_KHR, dpy, nullptr); }
  EGLSurface egl_surface(EGLDisplay ed, EGLConfig cfg) override {
    ew = wl_egl_window_create(surf, p->w, p->h);
    return eglCreatePlatformWindowSurface(ed, cfg, ew, nullptr);
  }
  void resize() override { wl_egl_window_resize(ew, p->w, p->h, 0, 0); }
  void set_fullscreen(bool on) override {
    if (on) {
      win_w = p->w, win_h = p->h;
      xdg_toplevel_set_fullscreen(top, nullptr);
    }
    else
      xdg_toplevel_unset_fullscreen(top);
  }
  void set_vsync(bool on) override { // (vsync itself: paced by the frame callbacks, in before_swap)
    if (tear)
      wp_tearing_control_v1_set_presentation_hint(tear, on ? WP_TEARING_CONTROL_V1_PRESENTATION_HINT_VSYNC
                                                           : WP_TEARING_CONTROL_V1_PRESENTATION_HINT_ASYNC);
  }
  // The pointer: hidden over the picture at full screen, shown with the menu open
  void update_pointer() override {
    for (auto &s : seats)
      update_pointer(*s);
  }
  void update_pointer(Seat &s) {
    if (!s.pointer || !s.in)
      return;
    if (p->is_fs && !p->menu->open) { // (as the compositor has it: it can begin or end that by itself)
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
  double swap(const Shown *field) override;
  bool wait(int field_fd, bool want_field, int ms) override;
  bool presents() const override { return pres; }
  std::string about() const override {
    return std::string("Wayland") + (pres ? ", presentation times" : ", NO presentation times") + (tearing ? ", tearing control" : ", no tearing control");
  }
};

using Seat = Wayland::Seat;

struct Pending { // a present the compositor will report on
  Wayland *h;
  Shown s;
};

// ---- the compositor's globals, the toplevel, presentation feedback

void on_global(void *d, wl_registry *r, uint32_t name, const char *iface, uint32_t ver);
void on_global_remove(void *d, wl_registry *, uint32_t name);
const wl_registry_listener kReg = {on_global, on_global_remove};

const xdg_wm_base_listener kWm = {+[](void *, xdg_wm_base *wm, uint32_t serial) { xdg_wm_base_pong(wm, serial); }};

const xdg_surface_listener kXs = {+[](void *d, xdg_surface *xs, uint32_t serial) {
  xdg_surface_ack_configure(xs, serial);
  static_cast<Wayland *>(d)->configured = true;
}};

const xdg_toplevel_listener kTop = {
    +[](void *d, xdg_toplevel *, int32_t w, int32_t h, wl_array *states) {
      auto *host = static_cast<Wayland *>(d);
      Impl *p = host->p;
      const bool was = std::exchange(p->is_fs, false);
      for (auto *s = static_cast<uint32_t *>(states->data); reinterpret_cast<char *>(s) < static_cast<char *>(states->data) + states->size; s++)
        p->is_fs |= *s == XDG_TOPLEVEL_STATE_FULLSCREEN;
      if (p->is_fs != was)
        host->update_pointer();
      if (w > 0 && h > 0)
        p->pend_w = w, p->pend_h = h;
      else // (the compositor leaves the size to us: back to the window's own)
        p->pend_w = host->win_w, p->pend_h = host->win_h;
    },
    +[](void *d, xdg_toplevel *) { static_cast<Wayland *>(d)->p->closed = true; },
    +[](void *, xdg_toplevel *, int32_t, int32_t) {},
    +[](void *, xdg_toplevel *, wl_array *) {}};

const wp_presentation_listener kPres = {
    +[](void *d, wp_presentation *, uint32_t clk) { static_cast<Wayland *>(d)->pclock = static_cast<clockid_t>(clk); }};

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
  q->s.t_presented = t + (now_s() - clock_s(q->h->pclock));
  q->s.vsync = flags & WP_PRESENTATION_FEEDBACK_KIND_VSYNC;
  q->s.zero_copy = flags & WP_PRESENTATION_FEEDBACK_KIND_ZERO_COPY;
  if (q->h->p->shown && *q->h->p->shown)
    (*q->h->p->shown)(q->s);
  wp_presentation_feedback_destroy(fb);
  delete q;
}
void fb_discarded(void *d, struct wp_presentation_feedback *fb) {
  auto *q = static_cast<Pending *>(d);
  q->s.t_presented = 0;
  if (q->h->p->shown && *q->h->p->shown)
    (*q->h->p->shown)(q->s);
  wp_presentation_feedback_destroy(fb);
  delete q;
}
const wp_presentation_feedback_listener kFb = {fb_sync_output, fb_presented, fb_discarded};

const wl_callback_listener kFrame = {+[](void *d, wl_callback *cb, uint32_t) {
  static_cast<Wayland *>(d)->p->waiting = false;
  wl_callback_destroy(cb);
}};

// ---- input, to Impl's key / press / drag / release

const wl_keyboard_listener kKeyboard = {
    +[](void *d, wl_keyboard *, uint32_t format, int32_t fd, uint32_t size) {
      auto *s = static_cast<Seat *>(d);
      void *map = format == WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1 && s->h->xkb ? mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd, 0) : MAP_FAILED;
      close(fd);
      if (map == MAP_FAILED)
        return;
      xkb_keymap *km = xkb_keymap_new_from_buffer(s->h->xkb, static_cast<const char *>(map), strnlen(static_cast<const char *>(map), size),
                                                  XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS);
      munmap(map, size);
      if (!km)
        return;
      xkb_state_unref(s->xkb), xkb_keymap_unref(s->keymap);
      s->keymap = km, s->xkb = xkb_state_new(km);
    },
    +[](void *d, wl_keyboard *, uint32_t, wl_surface *, wl_array *) { static_cast<Seat *>(d)->active = true, static_cast<Seat *>(d)->h->set_active(); },
    +[](void *d, wl_keyboard *, uint32_t, wl_surface *) { static_cast<Seat *>(d)->active = false, static_cast<Seat *>(d)->h->set_active(); },
    +[](void *d, wl_keyboard *, uint32_t, uint32_t, uint32_t key, uint32_t state) {
      auto *s = static_cast<Seat *>(d);
      if (state != WL_KEYBOARD_KEY_STATE_PRESSED)
        return;
      char typed[16] = {0}; // (what the key types in the layout, for a text field)
      if (s->xkb)
        xkb_state_key_get_utf8(s->xkb, key + 8, typed, sizeof typed);
      s->h->p->key(key, s->shift, typed);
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
      s->h->update_pointer(*s);
      s->h->p->point(s->x, s->y);
    },
    +[](void *d, wl_pointer *, uint32_t, wl_surface *) {
      auto *s = static_cast<Seat *>(d);
      s->in = s->button = false, s->h->p->point(-1, -1);
    },
    +[](void *d, wl_pointer *, uint32_t, wl_fixed_t x, wl_fixed_t y) {
      auto *s = static_cast<Seat *>(d);
      s->x = static_cast<float>(wl_fixed_to_double(x)), s->y = static_cast<float>(wl_fixed_to_double(y));
      s->button ? s->h->p->drag(s, s->x) : s->h->p->point(s->x, s->y);
    },
    +[](void *d, wl_pointer *, uint32_t, uint32_t time, uint32_t button, uint32_t state) {
      auto *s = static_cast<Seat *>(d);
      if (button != BTN_LEFT)
        return;
      s->button = state == WL_POINTER_BUTTON_STATE_PRESSED;
      if (s->button)
        s->h->p->press(s, s->x, s->y, time);
      else
        s->h->p->release(s);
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
        s->h->set_active();
      }
      if ((caps & WL_SEAT_CAPABILITY_POINTER) && !s->pointer) {
        s->pointer = wl_seat_get_pointer(seat);
        wl_pointer_add_listener(s->pointer, &kPointer, s);
      } else if (!(caps & WL_SEAT_CAPABILITY_POINTER)) {
        s->h->p->release(s);
        s->drop_pointer();
      }
    },
    +[](void *, wl_seat *, const char *) {}};

void on_global(void *d, wl_registry *r, uint32_t name, const char *iface, uint32_t ver) {
  auto *h = static_cast<Wayland *>(d);
  if (!strcmp(iface, wl_compositor_interface.name))
    h->comp = static_cast<wl_compositor *>(wl_registry_bind(r, name, &wl_compositor_interface, 4));
  else if (!strcmp(iface, xdg_wm_base_interface.name))
    h->wm = static_cast<xdg_wm_base *>(wl_registry_bind(r, name, &xdg_wm_base_interface, 1));
  else if (!strcmp(iface, wl_seat_interface.name)) {
    auto &s = *h->seats.emplace_back(std::make_unique<Seat>());
    s.h = h, s.name = name;
    s.seat = static_cast<wl_seat *>(wl_registry_bind(r, name, &wl_seat_interface, std::min(ver, 5u)));
    wl_seat_add_listener(s.seat, &kSeat, &s);
  } else if (!strcmp(iface, wl_shm_interface.name))
    h->shm = static_cast<wl_shm *>(wl_registry_bind(r, name, &wl_shm_interface, 1));
  else if (!strcmp(iface, wp_presentation_interface.name))
    h->pres = static_cast<wp_presentation *>(wl_registry_bind(r, name, &wp_presentation_interface, 1));
  else if (!strcmp(iface, wp_tearing_control_manager_v1_interface.name))
    h->tearing = static_cast<wp_tearing_control_manager_v1 *>(wl_registry_bind(r, name, &wp_tearing_control_manager_v1_interface, 1));
}

void on_global_remove(void *d, wl_registry *, uint32_t name) { // (a seat gone)
  auto *h = static_cast<Wayland *>(d);
  std::erase_if(h->seats, [h, name](const std::unique_ptr<Seat> &s) {
    if (s->name != name)
      return false;
    h->p->release(s.get());
    return true;
  });
  h->set_active();
}

Wayland::Wayland(Impl &impl, bool fullscreen) : p(&impl) {
  dpy = wl_display_connect(nullptr);
  if (!dpy)
    throw std::runtime_error("no Wayland display (WAYLAND_DISPLAY)");
  xkb = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
  reg = wl_display_get_registry(dpy);
  wl_registry_add_listener(reg, &kReg, this);
  wl_display_roundtrip(dpy);
  if (!comp || !wm)
    throw std::runtime_error("the compositor has no wl_compositor / xdg_wm_base");
  xdg_wm_base_add_listener(wm, &kWm, this);
  if (pres)
    wp_presentation_add_listener(pres, &kPres, this);
  surf = wl_compositor_create_surface(comp);
  xs = xdg_wm_base_get_xdg_surface(wm, surf);
  xdg_surface_add_listener(xs, &kXs, this);
  top = xdg_surface_get_toplevel(xs);
  xdg_toplevel_add_listener(top, &kTop, this);
  xdg_toplevel_set_title(top, "fpvNOW");
  xdg_toplevel_set_app_id(top, "fpvnow");
  if (fullscreen)
    xdg_toplevel_set_fullscreen(top, nullptr);
  if (tearing)
    tear = wp_tearing_control_manager_v1_get_tearing_control(tearing, surf);
  if (shm)
    cursor_theme = wl_cursor_theme_load(nullptr, 24, shm);
  wl_surface_commit(surf);
  while (!configured && wl_display_dispatch(dpy) >= 0) {
  }
  if (p->pend_w > 0)
    p->w = p->pend_w, p->h = p->pend_h;
}

Wayland::~Wayland() { // (after the EGL surface and display are gone: Impl's)
  if (ew)
    wl_egl_window_destroy(ew);
  if (tear)
    wp_tearing_control_v1_destroy(tear);
  seats.clear();
  if (cursor_theme)
    wl_cursor_theme_destroy(cursor_theme);
  if (top)
    xdg_toplevel_destroy(top);
  if (xs)
    xdg_surface_destroy(xs);
  if (surf)
    wl_surface_destroy(surf);
  if (dpy)
    wl_display_disconnect(dpy);
  xkb_context_unref(xkb);
}

double Wayland::swap(const Shown *field) {
  if (p->vsync) {
    wl_callback_add_listener(wl_surface_frame(surf), &kFrame, this);
    p->waiting = true;
  }
  Pending *q = nullptr;
  if (field && pres) {
    q = new Pending{this, *field};
    wp_presentation_feedback_add_listener(wp_presentation_feedback(pres, surf), &kFb, q);
  }
  eglSwapBuffers(p->ed, p->es);
  const double t = now_s();
  if (q) // (its report comes later, from the loop's dispatch)
    q->s.t_swapped = t;
  return t;
}

bool Wayland::wait(int field_fd, bool want_field, int ms) {
  // Wayland's events, then the decoders' fd: wait for either
  while (wl_display_prepare_read(dpy) != 0)
    if (wl_display_dispatch_pending(dpy) < 0) { // (the compositor is gone, seen in a swap: what is left is never dispatched)
      p->closed = true;
      return false;
    }
  wl_display_flush(dpy);
  pollfd fds[2] = {{wl_display_get_fd(dpy), POLLIN, 0}, {field_fd, POLLIN, 0}};
  if (poll(fds, want_field ? 2 : 1, ms) > 0 && (fds[0].revents & POLLIN))
    wl_display_read_events(dpy);
  else
    wl_display_cancel_read(dpy);
  if (wl_display_dispatch_pending(dpy) < 0 || (fds[0].revents & (POLLHUP | POLLERR))) // (the compositor is gone)
    p->closed = true;
  return want_field && (fds[1].revents & POLLIN);
}

} // namespace

std::unique_ptr<Host> wayland_host(Window::Impl &p, bool fullscreen) { return std::make_unique<Wayland>(p, fullscreen); }

} // namespace fpv
