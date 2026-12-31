// SPDX-License-Identifier: GPL-2.0-only
#include "screen.h"

#include <drm_fourcc.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/mman.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <utility>

namespace {
[[noreturn]] void fail(const std::string &what) { throw std::runtime_error("screen: " + what + ": " + std::strerror(errno)); }
double hz(const drmModeModeInfo &m) { return 1e3 * m.clock / (static_cast<double>(m.htotal) * m.vtotal); }
} // namespace

Screen::Screen(const char *card) {
  _fd = open(card, O_RDWR | O_CLOEXEC);
  if (_fd < 0) fail(card);
  try {
    if (drmSetMaster(_fd) && !drmIsMaster(_fd)) fail("another program has it");
    if (drmSetClientCap(_fd, DRM_CLIENT_CAP_UNIVERSAL_PLANES, 1) || drmSetClientCap(_fd, DRM_CLIENT_CAP_ATOMIC, 1)) fail("no atomic mode setting");
    drmModeRes *res = drmModeGetResources(_fd);
    if (!res) fail("resources");
    uint32_t crtcs = 0;
    for (int i = 0; i < res->count_connectors && !_connector; i++) {
      drmModeConnector *c = drmModeGetConnector(_fd, res->connectors[i]);
      if (!c) continue;
      if (c->connection == DRM_MODE_CONNECTED && c->count_modes > 0) {
        _connector = c->connector_id;
        _modes.assign(c->modes, c->modes + c->count_modes);
        for (int e = 0; e < c->count_encoders; e++)
          if (drmModeEncoder *enc = drmModeGetEncoder(_fd, c->encoders[e])) crtcs |= enc->possible_crtcs, drmModeFreeEncoder(enc);
      }
      drmModeFreeConnector(c);
    }
    for (int i = 0; i < res->count_crtcs && !_crtc; i++)
      if (crtcs >> i & 1) _crtc = res->crtcs[i], _pipe = i;
    drmModeFreeResources(res);
    errno = ENODEV;
    if (!_crtc) fail("none is connected");
    // the layer that is the screen's own (every one of this chip's scales)
    drmModePlaneRes *planes = drmModeGetPlaneResources(_fd);
    for (uint32_t i = 0; planes && i < planes->count_planes && !_plane; i++) {
      drmModePlane *p = drmModeGetPlane(_fd, planes->planes[i]);
      if (!p) continue;
      uint64_t type = 99;
      prop(p->plane_id, DRM_MODE_OBJECT_PLANE, "type", &type);
      if ((p->possible_crtcs >> _pipe & 1) && type == DRM_PLANE_TYPE_PRIMARY)
        for (uint32_t f = 0; f < p->count_formats; f++)
          if (p->formats[f] == DRM_FORMAT_XBGR8888) _plane = p->plane_id;
      drmModeFreePlane(p);
    }
    drmModeFreePlaneResources(planes);
    errno = ENODEV;
    if (!_plane) fail("no layer for R G B X");
    _fb_id = prop(_plane, DRM_MODE_OBJECT_PLANE, "FB_ID");
    if (pipe2(_wake, O_CLOEXEC)) fail("pipe");
  } catch (...) {
    close(_fd);
    throw;
  }
}

Screen::~Screen() {
  stop();
  if (drmModeAtomicReq *r = drmModeAtomicAlloc()) { // (dark, not a picture that stands still)
    add(r, _plane, DRM_MODE_OBJECT_PLANE, "FB_ID", 0);
    add(r, _plane, DRM_MODE_OBJECT_PLANE, "CRTC_ID", 0);
    drmModeAtomicCommit(_fd, r, 0, nullptr);
    drmModeAtomicFree(r);
  }
  free_buffers(_buf);
  close(_wake[0]), close(_wake[1]), close(_fd);
}

uint32_t Screen::prop(uint32_t object, uint32_t type, const char *name, uint64_t *value) const {
  uint32_t id = 0;
  drmModeObjectProperties *all = drmModeObjectGetProperties(_fd, object, type);
  for (uint32_t i = 0; all && i < all->count_props && !id; i++) {
    drmModePropertyRes *p = drmModeGetProperty(_fd, all->props[i]);
    if (p && !std::strcmp(p->name, name)) {
      id = p->prop_id;
      if (value) *value = all->prop_values[i];
    }
    drmModeFreeProperty(p);
  }
  drmModeFreeObjectProperties(all);
  return id;
}

void Screen::add(drmModeAtomicReq *r, uint32_t object, uint32_t type, const char *name, uint64_t value) const {
  drmModeAtomicAddProperty(r, object, prop(object, type, name), value);
}

void Screen::free_buffers(Buffer *of) {
  for (int i = 0; i < kBuffers; i++) {
    Buffer &b = of[i];
    if (b.map) munmap(b.map, b.size);
    if (b.fb) drmModeRmFB(_fd, b.fb);
    if (b.handle) drmModeDestroyDumbBuffer(_fd, b.handle);
    b = {};
  }
}

std::string Screen::mode() const {
  char s[64];
  std::snprintf(s, sizeof s, "%dx%d at %.2f Hz", _mode.hdisplay, _mode.vdisplay, hz(_mode));
  return s;
}

// The mode, and the picture's place in it; test: would it do?
bool Screen::commit(const drmModeModeInfo &m, uint32_t fb, double aspect, bool test) const {
  uint32_t blob = 0;
  if (drmModeCreatePropertyBlob(_fd, &m, sizeof m, &blob)) return false;
  int dw = static_cast<int>(std::lround(m.vdisplay * aspect)) & ~1, dh = m.vdisplay;
  if (dw > m.hdisplay) dw = m.hdisplay, dh = static_cast<int>(std::lround(dw / aspect)) & ~1;
  drmModeAtomicReq *r = drmModeAtomicAlloc();
  const uint32_t P = DRM_MODE_OBJECT_PLANE;
  add(r, _connector, DRM_MODE_OBJECT_CONNECTOR, "CRTC_ID", _crtc);
  add(r, _crtc, DRM_MODE_OBJECT_CRTC, "MODE_ID", blob);
  add(r, _crtc, DRM_MODE_OBJECT_CRTC, "ACTIVE", 1);
  add(r, _plane, P, "FB_ID", fb);
  add(r, _plane, P, "CRTC_ID", _crtc);
  add(r, _plane, P, "SRC_X", 0), add(r, _plane, P, "SRC_Y", 0);
  add(r, _plane, P, "SRC_W", static_cast<uint64_t>(_w) << 16), add(r, _plane, P, "SRC_H", static_cast<uint64_t>(_h) << 16);
  add(r, _plane, P, "CRTC_X", static_cast<uint64_t>((m.hdisplay - dw) / 2)), add(r, _plane, P, "CRTC_Y", static_cast<uint64_t>((m.vdisplay - dh) / 2));
  add(r, _plane, P, "CRTC_W", static_cast<uint64_t>(dw)), add(r, _plane, P, "CRTC_H", static_cast<uint64_t>(dh));
  const int rc = drmModeAtomicCommit(_fd, r, DRM_MODE_ATOMIC_ALLOW_MODESET | (test ? DRM_MODE_ATOMIC_TEST_ONLY : 0), nullptr);
  const int err = errno;
  drmModeAtomicFree(r);
  drmModeDestroyPropertyBlob(_fd, blob); // (the kernel keeps the mode that is on)
  errno = err;
  return !rc;
}

void Screen::set(int width, int height, double aspect, double rate) {
  stop();
  Buffer old[kBuffers];
  std::swap(old, _buf); // (the ones on the screen go when the new ones are on it)
  _w = width, _h = height;
  for (Buffer &b : _buf) {
    uint64_t size = 0, at = 0;
    if (drmModeCreateDumbBuffer(_fd, static_cast<uint32_t>(width), static_cast<uint32_t>(height), 32, 0, &b.handle, &b.pitch, &size)) fail("buffer");
    b.size = size;
    const uint32_t handles[4] = {b.handle}, pitches[4] = {b.pitch}, offsets[4] = {};
    if (drmModeAddFB2(_fd, static_cast<uint32_t>(width), static_cast<uint32_t>(height), DRM_FORMAT_XBGR8888, handles, pitches, offsets, &b.fb, 0)) fail("buffer's format");
    if (drmModeMapDumbBuffer(_fd, b.handle, &at)) fail("buffer's address");
    void *p = mmap(nullptr, b.size, PROT_READ | PROT_WRITE, MAP_SHARED, _fd, static_cast<off_t>(at));
    if (p == MAP_FAILED) fail("buffer's memory");
    b.map = static_cast<uint8_t *>(p);
    std::memset(b.map, 0, b.size);
  }

  // The modes in the order to try them
  const drmModeModeInfo *own = &_modes[0];
  for (const drmModeModeInfo &m : _modes)
    if (m.type & DRM_MODE_TYPE_PREFERRED) { own = &m; break; }
  const double shape = static_cast<double>(own->hdisplay) / own->vdisplay;
  const auto class_of = [&](const drmModeModeInfo &m) { // 0: as wanted. 1: of another shape. 2: larger than 1920x1080 (more than analog
    if (m.hdisplay > 1920 || m.vdisplay > 1080) return 2; // or a camera's 1080p has, at a lower rate). 3: interlaced
    if (m.flags & DRM_MODE_FLAG_INTERLACE) return 3;
    return std::fabs(static_cast<double>(m.hdisplay) / m.vdisplay - shape) < 0.02 * shape ? 0 : 1;
  };
  std::vector<drmModeModeInfo> order = _modes;
  std::stable_sort(order.begin(), order.end(), [&](const drmModeModeInfo &a, const drmModeModeInfo &b) {
    if (class_of(a) != class_of(b)) return class_of(a) < class_of(b);
    const int pa = a.hdisplay * a.vdisplay, pb = b.hdisplay * b.vdisplay;
    if (pa != pb) return pa > pb;
    if (rate > 0) return std::fabs(hz(a) - rate) < std::fabs(hz(b) - rate);
    return hz(a) > hz(b);
  });
  bool on = false;
  for (const drmModeModeInfo &m : order) {
    if (!commit(m, _buf[0].fb, aspect, true) || !commit(m, _buf[0].fb, aspect, false)) continue;
    _mode = m, on = true;
    break;
  }
  const int err = errno;
  free_buffers(old); // (off the screen now, or never on it again)
  errno = err;
  if (!on) fail("none of its modes works");
  _on = 0, _draw = 1, _wait = _next = -1;
  _shown = {};
  _events = std::thread([this] { listen(); });
}

void Screen::show(double t_first, double t_last) {
  std::lock_guard<std::mutex> l(_m);
  _buf[_draw].t_first = t_first, _buf[_draw].t_last = t_last;
  if (_wait >= 0) _shown.replaced++;
  _wait = _draw;
  if (_next < 0) flip();
  for (int i = 0; i < kBuffers; i++) // (three are in use at the most)
    if (i != _on && i != _next && i != _wait) { _draw = i; return; }
}

void Screen::flip() {
  drmModeAtomicReq *r = drmModeAtomicAlloc();
  drmModeAtomicAddProperty(r, _plane, _fb_id, _buf[_wait].fb);
  if (!drmModeAtomicCommit(_fd, r, DRM_MODE_ATOMIC_NONBLOCK | DRM_MODE_PAGE_FLIP_EVENT, this)) _next = std::exchange(_wait, -1);
  drmModeAtomicFree(r);
}

void Screen::flipped(double t) {
  std::lock_guard<std::mutex> l(_m);
  if (_next < 0) return;
  _on = std::exchange(_next, -1);
  _shown.pictures++;
  _shown.newest_ms.push_back(static_cast<float>(1e3 * (t - _buf[_on].t_last)));
  _shown.oldest_ms.push_back(static_cast<float>(1e3 * (t - _buf[_on].t_first)));
  if (_wait >= 0) flip();
}

void Screen::listen() {
  drmEventContext ev{};
  ev.version = 2;
  ev.page_flip_handler = [](int, unsigned, unsigned s, unsigned us, void *self) { static_cast<Screen *>(self)->flipped(s + 1e-6 * us); };
  for (;;) {
    pollfd p[2] = {{_fd, POLLIN, 0}, {_wake[0], POLLIN, 0}};
    if (poll(p, 2, -1) < 0 && errno != EINTR) return;
    if (p[1].revents) {
      char c;
      if (read(_wake[0], &c, 1) == 1) return;
    }
    if (p[0].revents & POLLIN) drmHandleEvent(_fd, &ev);
  }
}

void Screen::stop() {
  if (!_events.joinable()) return;
  { // (a refresh that is under way is waited for: the next change of the screen would be refused before it)
    for (int i = 0; i < 50; i++) {
      {
        std::lock_guard<std::mutex> l(_m);
        _wait = -1;
        if (_next < 0) break;
      }
      usleep(2000);
    }
  }
  if (write(_wake[1], "x", 1) != 1) return;
  _events.join();
}

Screen::Shown Screen::shown() {
  std::lock_guard<std::mutex> l(_m);
  return std::exchange(_shown, {});
}

bool Screen::shot(const char *path) {
  std::vector<uint8_t> rgb(static_cast<size_t>(_w) * _h * 3);
  {
    std::lock_guard<std::mutex> l(_m);
    if (_on < 0) return false;
    const Buffer &b = _buf[_on];
    std::vector<uint8_t> row(b.pitch);
    for (int y = 0; y < _h; y++) {
      std::memcpy(row.data(), b.map + static_cast<size_t>(y) * b.pitch, b.pitch);
      for (int x = 0; x < _w; x++) std::memcpy(&rgb[3 * (static_cast<size_t>(y) * _w + x)], &row[4 * static_cast<size_t>(x)], 3);
    }
  }
  FILE *f = std::fopen(path, "wb");
  if (!f) return false;
  std::fprintf(f, "P6\n%d %d\n255\n", _w, _h);
  const bool ok = std::fwrite(rgb.data(), 1, rgb.size(), f) == rgb.size();
  return !std::fclose(f) && ok;
}
