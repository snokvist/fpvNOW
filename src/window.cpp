// SPDX-License-Identifier: GPL-2.0-only
#include "window.h"

#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <poll.h>
#include <time.h>
#include <wayland-client.h>
#include <wayland-egl.h>

#include <cstdio>
#include <cstring>
#include <stdexcept>

#include "decode.h"
#include "presentation-time-client-protocol.h"
#include "tearing-control-v1-client-protocol.h"
#include "xdg-shell-client-protocol.h"

namespace fpv {

struct Window::Impl {
  bool vsync, fullscreen;
  wl_display *dpy = nullptr;
  wl_registry *reg = nullptr;
  wl_compositor *comp = nullptr;
  xdg_wm_base *wm = nullptr;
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
  int w = 1024, h = 768, pend_w = 0, pend_h = 0;
  bool configured = false, closed = false;
  GLuint prog = 0, tex = 0, vao = 0;
  int tex_w = 0, tex_h = 0;
  const std::function<void(const Shown &)> *shown = nullptr;
  bool waiting = false; // vsync: the frame callback of the last present has not come yet
};

namespace {

struct Pending { // a present the compositor will report on
  Window::Impl *w;
  Shown s;
};

void on_global(void *d, wl_registry *r, uint32_t name, const char *iface, uint32_t ver) {
  auto *p = static_cast<Window::Impl *>(d);
  if (!strcmp(iface, wl_compositor_interface.name))
    p->comp = static_cast<wl_compositor *>(wl_registry_bind(r, name, &wl_compositor_interface, 4));
  else if (!strcmp(iface, xdg_wm_base_interface.name))
    p->wm = static_cast<xdg_wm_base *>(wl_registry_bind(r, name, &xdg_wm_base_interface, 1));
  else if (!strcmp(iface, wp_presentation_interface.name))
    p->pres = static_cast<wp_presentation *>(wl_registry_bind(r, name, &wp_presentation_interface, 1));
  else if (!strcmp(iface, wp_tearing_control_manager_v1_interface.name))
    p->tearing = static_cast<wp_tearing_control_manager_v1 *>(wl_registry_bind(r, name, &wp_tearing_control_manager_v1_interface, 1));
  (void)ver;
}
void on_global_remove(void *, wl_registry *, uint32_t) {}
const wl_registry_listener kReg = {on_global, on_global_remove};

void on_ping(void *, xdg_wm_base *wm, uint32_t serial) { xdg_wm_base_pong(wm, serial); }
const xdg_wm_base_listener kWm = {on_ping};

void on_xs_configure(void *d, xdg_surface *xs, uint32_t serial) {
  auto *p = static_cast<Window::Impl *>(d);
  xdg_surface_ack_configure(xs, serial);
  p->configured = true;
}
const xdg_surface_listener kXs = {on_xs_configure};

void on_top_configure(void *d, xdg_toplevel *, int32_t w, int32_t h, wl_array *) {
  auto *p = static_cast<Window::Impl *>(d);
  if (w > 0 && h > 0)
    p->pend_w = w, p->pend_h = h;
}
void on_top_close(void *d, xdg_toplevel *) { static_cast<Window::Impl *>(d)->closed = true; }
void on_top_bounds(void *, xdg_toplevel *, int32_t, int32_t) {}
void on_top_caps(void *, xdg_toplevel *, wl_array *) {}
const xdg_toplevel_listener kTop = {on_top_configure, on_top_close, on_top_bounds, on_top_caps};

void on_clock(void *d, wp_presentation *, uint32_t clk) { static_cast<Window::Impl *>(d)->pclock = static_cast<clockid_t>(clk); }
const wp_presentation_listener kPres = {on_clock};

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

void on_frame_done(void *d, wl_callback *cb, uint32_t) {
  static_cast<Window::Impl *>(d)->waiting = false;
  wl_callback_destroy(cb);
}
const wl_callback_listener kFrame = {on_frame_done};

GLuint shader(GLenum kind, const char *src) {
  GLuint s = glCreateShader(kind);
  glShaderSource(s, 1, &src, nullptr);
  glCompileShader(s);
  GLint ok = 0;
  glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
  if (!ok) {
    char log[512];
    glGetShaderInfoLog(s, sizeof log, nullptr, log);
    throw std::runtime_error(std::string("shader: ") + log);
  }
  return s;
}

} // namespace

Window::Window(bool vsync, bool fullscreen) : _p(new Impl) {
  Impl &p = *_p;
  p.vsync = vsync, p.fullscreen = fullscreen;
  p.dpy = wl_display_connect(nullptr);
  if (!p.dpy)
    throw std::runtime_error("no Wayland display (WAYLAND_DISPLAY)");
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
  xdg_toplevel_set_title(p.top, "wsdr-fpv");
  xdg_toplevel_set_app_id(p.top, "wsdr-fpv");
  if (fullscreen)
    xdg_toplevel_set_fullscreen(p.top, nullptr);
  if (p.tearing && !vsync) {
    p.tear = wp_tearing_control_manager_v1_get_tearing_control(p.tearing, p.surf);
    wp_tearing_control_v1_set_presentation_hint(p.tear, WP_TEARING_CONTROL_V1_PRESENTATION_HINT_ASYNC);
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
                   "in vec2 uv; uniform sampler2D pic; out vec4 o;\n"
                   "void main() { o = vec4(texture(pic, uv).rgb, 1.0); }\n";
  p.prog = glCreateProgram();
  glAttachShader(p.prog, shader(GL_VERTEX_SHADER, vs));
  glAttachShader(p.prog, shader(GL_FRAGMENT_SHADER, fs));
  glLinkProgram(p.prog);
  glGenVertexArrays(1, &p.vao);
  glGenTextures(1, &p.tex);
  glBindTexture(GL_TEXTURE_2D, p.tex);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}

Window::~Window() {
  Impl &p = *_p;
  eglMakeCurrent(p.ed, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
  eglDestroySurface(p.ed, p.es);
  eglDestroyContext(p.ed, p.ctx);
  eglTerminate(p.ed);
  wl_egl_window_destroy(p.ew);
  if (p.tear)
    wp_tearing_control_v1_destroy(p.tear);
  xdg_toplevel_destroy(p.top);
  xdg_surface_destroy(p.xs);
  wl_surface_destroy(p.surf);
  wl_display_disconnect(p.dpy);
  delete _p;
}

std::string Window::describe() const {
  std::string s = "Wayland, OpenGL ES ";
  s += reinterpret_cast<const char *>(glGetString(GL_VERSION));
  s += _p->pres ? ", presentation times" : ", NO presentation times";
  s += _p->tearing ? ", tearing control" : ", no tearing control";
  s += _p->vsync ? ", vsync" : ", no vsync";
  return s;
}

void Window::run(int field_fd, const std::function<bool(Field &)> &take, const std::function<bool()> &stop,
                 const std::function<void(const Shown &)> &shown) {
  Impl &p = *_p;
  p.shown = &shown;
  Field f;
  const int wfd = wl_display_get_fd(p.dpy);
  while (!p.closed && !stop()) {
    // Wayland's events, then the decoders' fd: wait for either
    while (wl_display_prepare_read(p.dpy) != 0)
      wl_display_dispatch_pending(p.dpy);
    wl_display_flush(p.dpy);
    // (vsync: the decoders' fd only once the compositor has taken the last present; their newest field waits)
    pollfd fds[2] = {{wfd, POLLIN, 0}, {field_fd, POLLIN, 0}};
    const bool want_field = !(p.vsync && p.waiting);
    if (poll(fds, want_field ? 2 : 1, 100) > 0 && (fds[0].revents & POLLIN))
      wl_display_read_events(p.dpy);
    else
      wl_display_cancel_read(p.dpy);
    wl_display_dispatch_pending(p.dpy);
    if (!want_field || !(fds[1].revents & POLLIN) || !take(f))
      continue;
    if (p.pend_w > 0 && (p.pend_w != p.w || p.pend_h != p.h)) {
      p.w = p.pend_w, p.h = p.pend_h;
      wl_egl_window_resize(p.ew, p.w, p.h, 0, 0);
    }
    glBindTexture(GL_TEXTURE_2D, p.tex);
    if (f.width != p.tex_w || f.height != p.tex_h) {
      p.tex_w = f.width, p.tex_h = f.height;
      glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, f.width, f.height, 0, GL_RGBA, GL_UNSIGNED_BYTE, f.px.data());
    } else if (f.y1 > f.y0) { // (the rows that are new: a whole field, or the strips since the last draw)
      glTexSubImage2D(GL_TEXTURE_2D, 0, 0, f.y0, f.width, f.y1 - f.y0, GL_RGBA, GL_UNSIGNED_BYTE,
                      f.px.data() + static_cast<size_t>(f.y0) * f.width * 4);
    }
    // 4:3, black beside it
    int vw = p.w, vh = p.h;
    if (vw * 3 > vh * 4)
      vw = vh * 4 / 3;
    else
      vh = vw * 3 / 4;
    glViewport(0, 0, p.w, p.h);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glViewport((p.w - vw) / 2, (p.h - vh) / 2, vw, vh);
    glUseProgram(p.prog);
    glBindVertexArray(p.vao);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    if (p.vsync) {
      wl_callback_add_listener(wl_surface_frame(p.surf), &kFrame, &p);
      p.waiting = true;
    }
    Pending *q = nullptr;
    if (p.pres) {
      q = new Pending{&p, {f.seq, f.t_first, f.t_last, f.t_decoded, 0, 0, false, false}};
      wp_presentation_feedback_add_listener(wp_presentation_feedback(p.pres, p.surf), &kFb, q);
    }
    eglSwapBuffers(p.ed, p.es);
    const double t_swapped = now_s();
    // (the swap's own record: t_presented -1; the compositor's comes later)
    shown(Shown{f.seq, f.t_first, f.t_last, f.t_decoded, t_swapped, -1, false, false});
    if (q)
      q->s.t_swapped = t_swapped;
  }
}

} // namespace fpv
