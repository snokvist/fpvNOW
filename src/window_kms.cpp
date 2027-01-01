// SPDX-License-Identifier: GPL-2.0-only
// The window with no desktop at all (window_impl.h): the whole screen of a small board, by Linux's own interface to the display
// (KMS, atomic) and OpenGL ES on its buffers (GBM). Each picture goes up at the next refresh, the newest one where several are ready,
// and the display says when. A screen that is switched on or plugged in later, or another one, gets its own mode then. Keys: a keyboard, a remote over HDMI, and the board's front panel (panel.h); no pointer.
#include "decode.h"
#include "panel.h"
#include "window_impl.h"

#include <EGL/eglext.h>
#include <fcntl.h>
#include <gbm.h>
#include <linux/input.h>
#include <linux/netlink.h>
#include <poll.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>
#include <xf86drm.h>
#include <xf86drmMode.h>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <utility>

namespace fpv {

namespace {

using Impl = Window::Impl;

double hz(const drmModeModeInfo &m) { return 1e3 * m.clock / (static_cast<double>(m.htotal) * m.vtotal); }

// ---- keyboards, and what else has their keys: read here, and by nobody else meanwhile (a login on the console below)

class Keyboards {
public:
  Keyboards() : _news(inotify_init1(IN_NONBLOCK | IN_CLOEXEC)) {
    inotify_add_watch(_news, "/dev/input", IN_CREATE | IN_ATTRIB);
    look();
  }
  ~Keyboards() {
    for (const int fd : _fds)
      close(fd);
    close(_news);
  }
  void add_to(std::vector<pollfd> &p) const {
    p.push_back({_news, POLLIN, 0});
    for (const int fd : _fds)
      p.push_back({fd, POLLIN, 0});
  }
  void read(Impl &p) {
    for (size_t i = 0; i < _fds.size();) {
      input_event e;
      ssize_t n;
      while ((n = ::read(_fds[i], &e, sizeof e)) == static_cast<ssize_t>(sizeof e)) {
        if (e.type != EV_KEY)
          continue;
        if (e.code == KEY_LEFTSHIFT || e.code == KEY_RIGHTSHIFT)
          _shift = e.value;
        else if (e.value == 1) // (a held key's repeats: not, as on the desktops)
          p.key(e.code == KEY_SELECT || e.code == KEY_OK ? KEY_ENTER : e.code == KEY_EXIT || e.code == KEY_BACK ? KEY_ESC : e.code, _shift, typed(e.code));
      }
      if (n < 0 && (errno == EAGAIN || errno == EINTR))
        i++;
      else // (unplugged)
        close(_fds[i]), _fds.erase(_fds.begin() + static_cast<std::ptrdiff_t>(i)), _names.erase(_names.begin() + static_cast<std::ptrdiff_t>(i));
    }
    char news[4096];
    if (::read(_news, news, sizeof news) > 0)
      look();
  }

private:
  int _news;
  std::vector<int> _fds;
  std::vector<int> _names; // the N of /dev/input/eventN
  bool _shift = false;
  char _typed[2] = {0, 0};

  void look() {
    for (int i = 0; i < 64; i++) {
      if (std::find(_names.begin(), _names.end(), i) != _names.end())
        continue;
      const int fd = open(("/dev/input/event" + std::to_string(i)).c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
      if (fd < 0)
        continue;
      unsigned char keys[KEY_MAX / 8 + 1] = {0};
      const auto has = [&](int k) { return keys[k / 8] >> (k % 8) & 1; };
      if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof keys), keys) < 0 || has(BTN_SOUTH) || !(has(KEY_ENTER) || has(KEY_SELECT) || has(KEY_OK))) { // (a gamepad: gamepad.h)
        close(fd);
        continue;
      }
      ioctl(fd, EVIOCGRAB, 1);
      _fds.push_back(fd), _names.push_back(i);
    }
  }
  // What a key types, on an American keyboard: there is nobody here to ask for another
  const char *typed(unsigned code) {
    static constexpr const char *kRow[4] = {"1234567890-=", "qwertyuiop[]", "asdfghjkl;'`", "\\zxcvbnm,./"};
    static constexpr const char *kUp[4] = {"!@#$%^&*()_+", "QWERTYUIOP{}", "ASDFGHJKL:\"~", "|ZXCVBNM<>?"};
    static constexpr unsigned kFirst[4] = {KEY_1, KEY_Q, KEY_A, KEY_BACKSLASH};
    _typed[0] = code == KEY_SPACE ? ' ' : 0;
    for (int r = 0; r < 4; r++)
      if (code >= kFirst[r] && code < kFirst[r] + std::strlen(kRow[r]))
        _typed[0] = (_shift ? kUp : kRow)[r][code - kFirst[r]];
    return _typed;
  }
};

// ---- the display

struct Kms : Host {
  Impl *p;
  int fd = -1;
  uint32_t connector = 0, crtc = 0, plane = 0, fb_id = 0; // fb_id: the plane's property
  int pipe = 0;
  drmModeModeInfo mode{};
  gbm_device *gbm = nullptr;
  gbm_surface *surf = nullptr;
  gbm_bo *black = nullptr; // on the screen until the first picture
  Keyboards keyboards;
  Panel panel;

  struct Frame {
    gbm_bo *bo = nullptr;
    bool has = false; // a field is in it: s
    Shown s{};
  };
  EGLConfig cfg = nullptr;
  Frame on, next, ready; // on the screen; given to the display for the next refresh; for the one after
  int plugs = -1;        // the kernel's word of a screen plugged in or out
  bool known = false;    // the screen has said what it is
  double look_at = 0;    // (steady_s) ask it again then
  struct {
    int w = 0, h = 0;
    double hz = 0;
  } asked;               // set_mode()'s last
  double tried = 0;      // the display refused a picture then (steady_s)

  Kms(Impl &impl) : p(&impl) {
    try {
      find_screen();
      hear_of_plugs();
      gbm = gbm_create_device(fd);
      if (!gbm)
        throw std::runtime_error("the display has no graphics driver (GBM)");
      sort_modes();
      if (!try_modes(0, 0, 0))
        throw std::runtime_error(std::string("none of the screen's modes works: ") + std::strerror(errno));
      surf = surface();
    } catch (...) {
      done();
      throw;
    }
    p->is_fs = p->active = true;
    if (!known)
      look_at = steady_s() + 1;
  }
  ~Kms() override { done(); }
  // (after EGL is gone, and with it the surface's buffers: their framebuffers went with them, which leaves the screen dark)
  void done() {
    if (surf)
      gbm_surface_destroy(surf);
    if (black)
      gbm_bo_destroy(black);
    if (gbm)
      gbm_device_destroy(gbm);
    if (plugs >= 0)
      close(plugs);
    if (fd >= 0)
      close(fd);
  }

  void hear_of_plugs() {
    plugs = socket(AF_NETLINK, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, NETLINK_KOBJECT_UEVENT);
    sockaddr_nl a{};
    a.nl_family = AF_NETLINK, a.nl_groups = 1;
    if (plugs >= 0 && bind(plugs, reinterpret_cast<const sockaddr *>(&a), sizeof a) != 0)
      close(plugs), plugs = -1;
  }
  // The screen's modes, asked of it anew. False: none is there
  bool read_modes() {
    drmModeConnector *k = drmModeGetConnector(fd, connector);
    const bool there = k && k->connection == DRM_MODE_CONNECTED && k->count_modes > 0;
    if (there)
      _modes.assign(k->modes, k->modes + k->count_modes), known = k->mmWidth > 0; // (its size comes with its own data only)
    drmModeFreeConnector(k);
    return there;
  }
  // Something was plugged, or the screen has not said yet what it is (a few kinds say nothing while they wake up; the kernel then offers
  // the modes that every screen has)
  void look(double at, bool plugged) {
    look_at = at + 3;
    const bool was = known;
    const std::vector<drmModeModeInfo> before = _modes;
    if (!read_modes()) {
      look_at = 0; // (out: until something is plugged in)
      _modes = before;
      return;
    }
    sort_modes();
    if (known)
      look_at = 0;
    if (!plugged && known == was)
      return;
    drop(ready, 0);
    settle();
    if ((asked.w || asked.hz > 0) ? !change(asked.w, asked.h, asked.hz) && !change(0, 0, 0) : !change(0, 0, 0))
      std::fprintf(stderr, "screen: none of its modes works: %s\n", std::strerror(errno));
    modes_new = true;
    std::fprintf(stderr, "screen: %s\n", about().c_str());
  }

  // The first screen that is connected, on whatever card (a board's display and its graphics chip are two)
  bool any_screen(std::string &why) {
    for (int c = 0; c < 8 && !crtc; c++) {
      fd = open(("/dev/dri/card" + std::to_string(c)).c_str(), O_RDWR | O_CLOEXEC);
      drmModeRes *res = fd >= 0 ? drmModeGetResources(fd) : nullptr;
      if (res && res->count_crtcs > 0 && (drmSetClientCap(fd, DRM_CLIENT_CAP_UNIVERSAL_PLANES, 1) || drmSetClientCap(fd, DRM_CLIENT_CAP_ATOMIC, 1)))
        why = "the display driver knows no atomic changes";
      else if (res)
        for (int i = 0; i < res->count_connectors && !crtc; i++) {
          drmModeConnector *k = drmModeGetConnector(fd, res->connectors[i]);
          if (k && k->connection == DRM_MODE_CONNECTED && k->count_modes > 0)
            for (int e = 0; e < k->count_encoders && !crtc; e++)
              if (drmModeEncoder *enc = drmModeGetEncoder(fd, k->encoders[e])) {
                for (int i2 = 0; i2 < res->count_crtcs && !crtc; i2++)
                  if (enc->possible_crtcs >> i2 & 1)
                    connector = k->connector_id, crtc = res->crtcs[i2], pipe = i2, _modes.assign(k->modes, k->modes + k->count_modes), known = k->mmWidth > 0;
                drmModeFreeEncoder(enc);
              }
          drmModeFreeConnector(k);
        }
      drmModeFreeResources(res);
      if (!crtc && fd >= 0)
        close(fd), fd = -1;
    }
    return crtc != 0;
  }
  void find_screen() {
    std::string why;
    for (bool told = false; !any_screen(why); told = true) {
      if (!why.empty())
        throw std::runtime_error(why);
      // (one that is off, or just losing another program's picture: some take 20 s to come back)
      if (!told)
        std::fprintf(stderr, "no screen is connected: waiting for one\n");
      if (poll(nullptr, 0, 500) < 0) // (Ctrl-C, or the system's stop)
        throw std::runtime_error("stopped while it waited for a screen");
    }
    if (drmSetMaster(fd) != 0 && !drmIsMaster(fd))
      throw std::runtime_error("another program has the screen");
    drmModePlaneRes *all = drmModeGetPlaneResources(fd);
    for (uint32_t i = 0; all && i < all->count_planes && !plane; i++)
      if (drmModePlane *l = drmModeGetPlane(fd, all->planes[i])) {
        uint64_t type = ~0ull;
        prop(l->plane_id, DRM_MODE_OBJECT_PLANE, "type", &type);
        if ((l->possible_crtcs >> pipe & 1) && type == DRM_PLANE_TYPE_PRIMARY)
          plane = l->plane_id;
        drmModeFreePlane(l);
      }
    drmModeFreePlaneResources(all);
    if (!plane)
      throw std::runtime_error("the display has no layer for a picture");
    fb_id = prop(plane, DRM_MODE_OBJECT_PLANE, "FB_ID");
  }

  uint32_t prop(uint32_t object, uint32_t type, const char *name, uint64_t *value = nullptr) const {
    uint32_t id = 0;
    drmModeObjectProperties *all = drmModeObjectGetProperties(fd, object, type);
    for (uint32_t i = 0; all && i < all->count_props && !id; i++) {
      drmModePropertyRes *r = drmModeGetProperty(fd, all->props[i]);
      if (r && !std::strcmp(r->name, name)) {
        id = r->prop_id;
        if (value)
          *value = all->prop_values[i];
      }
      drmModeFreeProperty(r);
    }
    drmModeFreeObjectProperties(all);
    return id;
  }

  // A buffer's framebuffer, made once and gone with it
  uint32_t framebuffer(gbm_bo *bo) const {
    if (const void *u = gbm_bo_get_user_data(bo))
      return static_cast<uint32_t>(reinterpret_cast<uintptr_t>(u));
    const uint32_t handles[4] = {gbm_bo_get_handle(bo).u32}, pitches[4] = {gbm_bo_get_stride(bo)}, offsets[4] = {gbm_bo_get_offset(bo, 0)};
    uint32_t fb = 0;
    if (drmModeAddFB2(fd, gbm_bo_get_width(bo), gbm_bo_get_height(bo), GBM_FORMAT_XRGB8888, handles, pitches, offsets, &fb, 0) != 0)
      throw std::runtime_error(std::string("the display does not take the graphics driver's buffers: ") + std::strerror(errno));
    gbm_bo_set_user_data(bo, reinterpret_cast<void *>(static_cast<uintptr_t>(fb)), [](gbm_bo *b, void *u) {
      drmModeRmFB(gbm_device_get_fd(gbm_bo_get_device(b)), static_cast<uint32_t>(reinterpret_cast<uintptr_t>(u)));
    });
    return fb;
  }

  gbm_surface *surface() const {
    gbm_surface *s = gbm_surface_create(gbm, mode.hdisplay, mode.vdisplay, GBM_FORMAT_XRGB8888, GBM_BO_USE_SCANOUT | GBM_BO_USE_RENDERING);
    if (!s)
      throw std::runtime_error("no buffers for the screen");
    return s;
  }

  // The modes as they are to be tried where nobody chose one, by the screen: of its sizes the largest up to 1920x1080, in the shape of
  // the one it prefers, and of that the highest rate
  void sort_modes() {
    const drmModeModeInfo *own = &_modes[0];
    for (const drmModeModeInfo &m : _modes)
      if (m.type & DRM_MODE_TYPE_PREFERRED) {
        own = &m;
        break;
      }
    const double shape = static_cast<double>(own->hdisplay) / own->vdisplay;
    const auto last = [&](const drmModeModeInfo &m) { // 0: as wanted
      if (m.flags & DRM_MODE_FLAG_INTERLACE)
        return 3;
      if (m.hdisplay > 1920 || m.vdisplay > 1080) // (more than any of the pictures has, at a lower rate, and dearer to draw)
        return 2;
      return std::fabs(static_cast<double>(m.hdisplay) / m.vdisplay - shape) < 0.02 * shape ? 0 : 1;
    };
    std::stable_sort(_modes.begin(), _modes.end(), [&](const drmModeModeInfo &a, const drmModeModeInfo &b) {
      if (last(a) != last(b))
        return last(a) < last(b);
      const int pa = a.hdisplay * a.vdisplay, pb = b.hdisplay * b.vdisplay;
      return pa != pb ? pa > pb : hz(a) > hz(b);
    });
  }
  // The first of them that is as asked (0: any) and that the board can give: on, and black
  bool try_modes(int w, int h, double rate) {
    for (const drmModeModeInfo &m : _modes) {
      if ((w && (m.hdisplay != w || m.vdisplay != h)) || (rate > 0 && std::fabs(hz(m) - rate) > 0.02))
        continue;
      gbm_bo *bo = gbm_bo_create(gbm, m.hdisplay, m.vdisplay, GBM_FORMAT_XRGB8888, GBM_BO_USE_SCANOUT | GBM_BO_USE_RENDERING);
      if (!bo)
        continue;
      if (commit(m, framebuffer(bo), true) && commit(m, framebuffer(bo), false)) {
        if (black)
          gbm_bo_destroy(black);
        mode = m, black = bo;
        p->w = m.hdisplay, p->h = m.vdisplay;
        return true;
      }
      gbm_bo_destroy(bo);
    }
    return false;
  }
  std::vector<ScreenMode> modes() override {
    std::vector<ScreenMode> v;
    for (const drmModeModeInfo &m : _modes) {
      const bool now = !std::memcmp(&m, &mode, sizeof m);
      if ((m.flags & DRM_MODE_FLAG_INTERLACE) || std::any_of(v.begin(), v.end(), [&](const ScreenMode &s) { return s.w == m.hdisplay && s.h == m.vdisplay && std::fabs(s.hz - hz(m)) < 0.02; }))
        continue;
      gbm_bo *bo = now ? nullptr : gbm_bo_create(gbm, m.hdisplay, m.vdisplay, GBM_FORMAT_XRGB8888, GBM_BO_USE_SCANOUT | GBM_BO_USE_RENDERING);
      if (now || (bo && commit(m, framebuffer(bo), true)))
        v.push_back({m.hdisplay, m.vdisplay, hz(m), now});
      if (bo)
        gbm_bo_destroy(bo);
    }
    return v;
  }
  bool set_mode(int w, int h, double rate) override {
    asked = {w, h, rate};
    // (what is on already: no dark screen for it)
    for (const drmModeModeInfo &m : _modes)
      if ((!w || (m.hdisplay == w && m.vdisplay == h)) && (rate <= 0 || std::fabs(hz(m) - rate) <= 0.02)) {
        if (!std::memcmp(&m, &mode, sizeof m))
          return true;
        break;
      }
    drop(ready, 0);
    settle();
    return change(w, h, rate);
  }
  void settle() { // a picture on its way to the screen: with it the display refuses another mode
    for (int i = 0; i < 20 && next.bo; i++) {
      pollfd f{fd, POLLIN, 0};
      if (poll(&f, 1, 20) > 0)
        events();
    }
  }
  bool change(int w, int h, double rate) {
    if (!try_modes(w, h, rate))
      return false;
    drop(on, 1), drop(next, 0);
    if (cfg) { // the pictures in the new size
      eglMakeCurrent(p->ed, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
      eglDestroySurface(p->ed, p->es);
      gbm_surface_destroy(std::exchange(surf, nullptr));
      surf = surface();
      p->es = egl_surface(p->ed, cfg);
      if (p->es == EGL_NO_SURFACE || !eglMakeCurrent(p->ed, p->es, p->es, p->ctx))
        throw std::runtime_error("EGL: no surface in the screen's new size");
    }
    p->waiting = false, p->dirty = true;
    return true;
  }
  bool commit(const drmModeModeInfo &m, uint32_t fb, bool test) const {
    uint32_t blob = 0;
    if (drmModeCreatePropertyBlob(fd, &m, sizeof m, &blob) != 0)
      return false;
    drmModeAtomicReq *r = drmModeAtomicAlloc();
    const auto add = [&](uint32_t object, uint32_t type, const char *name, uint64_t v) { drmModeAtomicAddProperty(r, object, prop(object, type, name), v); };
    const uint64_t w = m.hdisplay, h = m.vdisplay;
    add(connector, DRM_MODE_OBJECT_CONNECTOR, "CRTC_ID", crtc);
    add(crtc, DRM_MODE_OBJECT_CRTC, "MODE_ID", blob);
    add(crtc, DRM_MODE_OBJECT_CRTC, "ACTIVE", 1);
    for (const auto &[name, v] : {std::pair<const char *, uint64_t>{"FB_ID", fb}, {"CRTC_ID", crtc}, {"SRC_X", 0}, {"SRC_Y", 0}, {"SRC_W", w << 16}, {"SRC_H", h << 16},
                                  {"CRTC_X", 0}, {"CRTC_Y", 0}, {"CRTC_W", w}, {"CRTC_H", h}})
      add(plane, DRM_MODE_OBJECT_PLANE, name, v);
    const int rc = drmModeAtomicCommit(fd, r, DRM_MODE_ATOMIC_ALLOW_MODESET | (test ? DRM_MODE_ATOMIC_TEST_ONLY : 0), nullptr), err = errno;
    drmModeAtomicFree(r);
    drmModeDestroyPropertyBlob(fd, blob); // (the kernel keeps the mode that is on)
    errno = err;
    return rc == 0;
  }

  EGLDisplay egl_display() override { return eglGetPlatformDisplay(EGL_PLATFORM_GBM_KHR, gbm, nullptr); }
  EGLint visual() const override { return GBM_FORMAT_XRGB8888; }
  EGLSurface egl_surface(EGLDisplay ed, EGLConfig c) override {
    cfg = c;
    return eglCreatePlatformWindowSurface(ed, cfg, surf, nullptr);
  }
  void set_fullscreen(bool) override {} // (it is)
  void set_vsync(bool) override {}      // (Impl::waiting)

  // ---- pictures

  void drop(Frame &f, double presented) { // off the screen, or never on it
    if (f.bo)
      gbm_surface_release_buffer(surf, f.bo);
    if (f.has && p->shown && presented == 0)
      f.s.t_presented = 0, (*p->shown)(f.s);
    f = {};
  }
  double swap(const Shown *field) override {
    eglSwapBuffers(p->ed, p->es);
    const double t = now_s();
    gbm_bo *bo = gbm_surface_lock_front_buffer(surf);
    if (!bo)
      return t;
    drop(ready, 0); // (a newer one is here before its refresh)
    ready.bo = bo;
    if (field)
      ready.has = true, ready.s = *field, ready.s.t_swapped = t;
    p->waiting = p->vsync;
    if (!next.bo)
      flip();
    return t;
  }
  void flip() { // the ready one: at the next refresh, once the graphics chip is done with it
    drmModeAtomicReq *r = drmModeAtomicAlloc();
    drmModeAtomicAddProperty(r, plane, fb_id, framebuffer(ready.bo));
    if (drmModeAtomicCommit(fd, r, DRM_MODE_ATOMIC_NONBLOCK | DRM_MODE_PAGE_FLIP_EVENT, this) == 0) {
      next = std::exchange(ready, {});
    } else { // (the next picture tries again)
      if (const double at = steady_s(); at - tried > 10)
        tried = at, std::fprintf(stderr, "the display refuses a picture: %s\n", std::strerror(errno));
      drop(ready, 0);
      p->waiting = false;
    }
    drmModeAtomicFree(r);
  }
  void flipped(double at) { // at: on the display's clock (CLOCK_MONOTONIC)
    if (!next.bo)
      return;
    drop(on, 1);
    on = std::exchange(next, {});
    if (on.has && p->shown) {
      timespec m;
      clock_gettime(CLOCK_MONOTONIC, &m);
      on.s.t_presented = at + (now_s() - (static_cast<double>(m.tv_sec) + 1e-9 * static_cast<double>(m.tv_nsec)));
      on.s.vsync = on.s.zero_copy = true;
      (*p->shown)(on.s);
      on.has = false;
    }
    p->waiting = false;
    if (ready.bo)
      flip();
  }

  void events() {
    drmEventContext e{};
    e.version = 2;
    e.page_flip_handler = [](int, unsigned, unsigned s, unsigned us, void *self) { static_cast<Kms *>(self)->flipped(s + 1e-6 * us); };
    drmHandleEvent(fd, &e);
  }
  bool wait(int field_fd, bool want_field, int ms) override {
    std::vector<pollfd> &f = _poll;
    f.clear();
    f.push_back({fd, POLLIN, 0});
    f.push_back({want_field ? field_fd : -1, POLLIN, 0});
    f.push_back({panel.fd(), POLLIN, 0});
    f.push_back({plugs, POLLIN, 0});
    keyboards.add_to(f);
    poll(f.data(), f.size(), ms);
    if (f[0].revents & POLLIN)
      events();
    bool plugged = false;
    if (f[3].revents & POLLIN) {
      char word[4096];
      ssize_t n;
      while ((n = recv(plugs, word, sizeof word, 0)) > 0) // (strings, one after the other)
        plugged |= memmem(word, static_cast<size_t>(n), "HOTPLUG=1", 9) != nullptr;
    }
    if (const double at = steady_s(); plugged || (look_at > 0 && at >= look_at))
      look(at, plugged);
    if (std::any_of(f.begin() + 4, f.end(), [](const pollfd &x) { return x.revents != 0; }))
      keyboards.read(*p);
    if (p->menu)
      for (const unsigned k : panel.read(steady_s()))
        p->key(k, false, "", true);
    return want_field && (f[1].revents & POLLIN);
  }
  std::string about() const override {
    char s[96];
    std::snprintf(s, sizeof s, "the screen itself (KMS), %dx%d at %.0f Hz%s", mode.hdisplay, mode.vdisplay, hz(mode), panel.fd() >= 0 ? ", front panel" : "");
    return s;
  }
  bool presents() const override { return true; }

private:
  std::vector<drmModeModeInfo> _modes;
  std::vector<pollfd> _poll;
};

} // namespace

std::unique_ptr<Host> kms_host(Window::Impl &p) { return std::make_unique<Kms>(p); }

} // namespace fpv
