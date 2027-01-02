// SPDX-License-Identifier: GPL-2.0-only
// The display's layer for finished pictures (src/window_kms.cpp: layer_put) on a display that is made up here: which plane is taken, in what
// order, size and colours; that a picture's buffer stays its own until the display is done with it; one framebuffer for each buffer, however
// often it comes round; a size the display refuses; hiding, another mode, and the analog pictures in the same layer. Linux's display library is
// not linked and no file of /dev is opened: nothing here can get to the real screen.
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <cstdio>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <vector>

#include "../src/decode.h"
#include "../src/panel.h"
#include "../src/window_impl.h"

static int fake_open(const char *path, int) { // (the one card; no keyboards)
  if (std::string(path) != "/dev/dri/card0")
    return -1;
  const int fd = memfd_create("card", MFD_CLOEXEC);
  return ftruncate(fd, 64 << 20) == 0 ? fd : -1;
}
#define open(...) fake_open(__VA_ARGS__)
#include "../src/window_kms.cpp"
#undef open

// ---- the display

namespace {

struct Fb {
  uint32_t format, w, h, handle;
};
struct Screen {
  bool nv12 = true; // one of its planes takes it
  std::map<uint32_t, uint64_t> now, next; // properties
  bool pending = false;
  void *data = nullptr;
  std::map<uint32_t, Fb> fbs;
  std::map<ino_t, uint32_t> handles;
  uint32_t last = 1000;
  int made = 0;   // framebuffers, ever
  bool bad = false; // a framebuffer went while it was on the screen
  bool refuse = false; // every new picture in the layer
  std::function<void()> meanwhile; // at each refresh
} g;

constexpr uint32_t kConnector = 5, kCrtc = 6, kWindow = 31, kRgb = 41, kVideo = 42;
const std::vector<const char *> kNames = {"type", "FB_ID", "CRTC_ID", "SRC_X", "SRC_Y", "SRC_W", "SRC_H", "CRTC_X", "CRTC_Y", "CRTC_W", "CRTC_H", "zpos", "COLOR_ENCODING", "COLOR_RANGE", "MODE_ID", "ACTIVE"};
uint32_t id(uint32_t object, const std::string &name) {
  for (size_t i = 0; i < kNames.size(); i++)
    if (name == kNames[i])
      return object * 100 + static_cast<uint32_t>(i);
  return 0;
}
uint64_t at(uint32_t object, const char *name) { return g.now[id(object, name)]; }
drmModeModeInfo mode(uint16_t w, uint16_t h) {
  drmModeModeInfo m{};
  m.hdisplay = w, m.vdisplay = h, m.htotal = 2000, m.vtotal = 1000, m.clock = 120000;
  return m;
}
std::vector<uint32_t> formats(uint32_t plane) {
  std::vector<uint32_t> f{GBM_FORMAT_XRGB8888, GBM_FORMAT_ARGB8888, GBM_FORMAT_XBGR8888};
  if (plane == kVideo && g.nv12)
    f.push_back(fpv::kNv12);
  return f;
}
// One refresh: what was given to the display is on the screen
template <class K> void refresh(K &k) {
  if (g.pending)
    k.events();
}

} // namespace

struct _drmModeAtomicReq {
  std::vector<std::pair<uint32_t, uint64_t>> set;
};
struct gbm_bo {
  uint32_t w, h;
  void *user = nullptr;
  void (*gone)(gbm_bo *, void *) = nullptr;
};
struct gbm_surface {
  uint32_t w, h;
  std::vector<gbm_bo *> all, free;
};

extern "C" {
int drmSetClientCap(int, uint64_t, uint64_t) { return 0; }
int drmSetMaster(int) { return 0; }
int drmIsMaster(int) { return 1; }
drmModeResPtr drmModeGetResources(int) {
  static uint32_t crtc = kCrtc, connector = kConnector;
  static drmModeRes r{};
  r.count_crtcs = r.count_connectors = 1, r.crtcs = &crtc, r.connectors = &connector;
  return &r;
}
void drmModeFreeResources(drmModeResPtr) {}
uint32_t screen_mm = 500; // (0: a screen that does not say how large it is)
int asked_screen = 0;
drmModeConnectorPtr drmModeGetConnector(int, uint32_t) {
  static drmModeModeInfo modes[2] = {mode(1920, 1080), mode(1280, 720)};
  static uint32_t encoder = 7;
  static drmModeConnector k{};
  k.connector_id = kConnector, k.connection = DRM_MODE_CONNECTED, k.count_modes = 2, k.modes = modes, k.count_encoders = 1, k.encoders = &encoder, k.mmWidth = screen_mm, asked_screen++;
  return &k;
}
void drmModeFreeConnector(drmModeConnectorPtr) {}
drmModeEncoderPtr drmModeGetEncoder(int, uint32_t) {
  static drmModeEncoder e{};
  e.possible_crtcs = 1;
  return &e;
}
void drmModeFreeEncoder(drmModeEncoderPtr) {}
drmModePlaneResPtr drmModeGetPlaneResources(int) {
  static uint32_t planes[3] = {kWindow, kRgb, kVideo};
  static drmModePlaneRes r{3, planes};
  return &r;
}
void drmModeFreePlaneResources(drmModePlaneResPtr) {}
drmModePlanePtr drmModeGetPlane(int, uint32_t plane) {
  static std::vector<uint32_t> f;
  static drmModePlane p{};
  f = formats(plane);
  p.plane_id = plane, p.possible_crtcs = 1, p.formats = f.data(), p.count_formats = static_cast<uint32_t>(f.size());
  return &p;
}
void drmModeFreePlane(drmModePlanePtr) {}
drmModeObjectPropertiesPtr drmModeObjectGetProperties(int, uint32_t object, uint32_t) {
  static std::vector<uint32_t> ids;
  static std::vector<uint64_t> values;
  static drmModeObjectProperties all{};
  ids.clear(), values.clear();
  for (const char *n : kNames)
    ids.push_back(id(object, n)), values.push_back(std::string(n) == "type" ? (object == kWindow ? DRM_PLANE_TYPE_PRIMARY : object == kVideo ? DRM_PLANE_TYPE_CURSOR : DRM_PLANE_TYPE_OVERLAY) : 0);
  all.count_props = static_cast<uint32_t>(ids.size()), all.props = ids.data(), all.prop_values = values.data();
  return &all;
}
void drmModeFreeObjectProperties(drmModeObjectPropertiesPtr) {}
drmModePropertyPtr drmModeGetProperty(int, uint32_t prop) {
  static drmModePropertyRes r{};
  r.prop_id = prop, std::snprintf(r.name, sizeof r.name, "%s", kNames[prop % 100]);
  return &r;
}
void drmModeFreeProperty(drmModePropertyPtr) {}
int drmModeCreatePropertyBlob(int, const void *, size_t, uint32_t *b) { return *b = ++g.last, 0; }
int drmModeDestroyPropertyBlob(int, uint32_t) { return 0; }
int drmModeAddFB2(int, uint32_t w, uint32_t h, uint32_t format, const uint32_t handles[4], const uint32_t[4], const uint32_t offsets[4], uint32_t *fb, uint32_t) {
  if (format == fpv::kNv12 && (handles[1] != handles[0] || offsets[1] < w * h))
    return errno = EINVAL, -1;
  g.fbs[*fb = ++g.last] = {format, w, h, handles[0]}, g.made++;
  return 0;
}
int drmModeRmFB(int, uint32_t fb) {
  for (const uint32_t p : {kWindow, kRgb, kVideo})
    g.bad |= at(p, "FB_ID") == fb || (g.pending && g.next[id(p, "FB_ID")] == fb);
  return g.fbs.erase(fb), 0;
}
int drmModeCreateDumbBuffer(int, uint32_t w, uint32_t h, uint32_t bpp, uint32_t, uint32_t *handle, uint32_t *pitch, uint64_t *size) { return *handle = ++g.last, *pitch = w * bpp / 8, *size = static_cast<uint64_t>(*pitch) * h, 0; }
int drmModeDestroyDumbBuffer(int, uint32_t) { return 0; }
int drmModeMapDumbBuffer(int, uint32_t, uint64_t *off) {
  static uint64_t next = 0;
  return *off = next, next = (next + (4 << 20)) % (48 << 20), 0;
}
int drmPrimeHandleToFD(int, uint32_t handle, uint32_t, int *out) { return (*out = memfd_create("out", MFD_CLOEXEC)) < 0 || ftruncate(*out, handle) ? -1 : 0; } // (its size: which one it is)
int drmPrimeFDToHandle(int, int fd, uint32_t *handle) {
  struct stat s{};
  fstat(fd, &s);
  uint32_t &h = g.handles[s.st_ino];
  return *handle = h = h ? h : ++g.last, 0;
}
int drmCloseBufferHandle(int, uint32_t handle) { return std::erase_if(g.handles, [&](const auto &h) { return h.second == handle; }), 0; }
drmModeAtomicReqPtr drmModeAtomicAlloc() { return new _drmModeAtomicReq; }
void drmModeAtomicFree(drmModeAtomicReqPtr r) { delete r; }
int drmModeAtomicAddProperty(drmModeAtomicReqPtr r, uint32_t object, uint32_t prop, uint64_t value) { return prop && prop / 100 == object ? (r->set.push_back({prop, value}), 1) : -1; }
int drmModeAtomicCommit(int, drmModeAtomicReqPtr r, uint32_t flags, void *data) {
  std::map<uint32_t, uint64_t> s = g.now;
  for (const auto &[prop, value] : r->set)
    s[prop] = value;
  if (g.pending && !(flags & DRM_MODE_ATOMIC_TEST_ONLY))
    return errno = EBUSY, -1;
  for (const uint32_t p : {kWindow, kRgb, kVideo})
    if (const auto fb = static_cast<uint32_t>(s[id(p, "FB_ID")])) {
      if (p == kVideo && g.refuse && std::any_of(r->set.begin(), r->set.end(), [](const auto &x) { return x.first == id(kVideo, "FB_ID"); }))
        return errno = EINVAL, -1;
      const auto f = formats(p);
      const auto v = [&](const char *n) { return s[id(p, n)]; };
      if (!g.fbs.contains(fb) || std::find(f.begin(), f.end(), g.fbs[fb].format) == f.end() || v("SRC_W") >> 16 != g.fbs[fb].w || (v("SRC_W") >> 16) > 8 * v("CRTC_W") || v("CRTC_X") + v("CRTC_W") > 1920)
        return errno = EINVAL, -1;
    }
  if (flags & DRM_MODE_ATOMIC_TEST_ONLY)
    return 0;
  if (flags & DRM_MODE_PAGE_FLIP_EVENT)
    g.pending = true, g.next = s, g.data = data;
  else
    g.now = s;
  return 0;
}
int drmHandleEvent(int, drmEventContextPtr e) {
  if (g.meanwhile)
    g.meanwhile();
  return g.pending = false, g.now = g.next, e->page_flip_handler(0, 0, 1, 0, g.data), 0;
}

gbm_device *gbm_create_device(int fd) { return reinterpret_cast<gbm_device *>(static_cast<intptr_t>(fd)); }
int gbm_device_get_fd(gbm_device *d) { return static_cast<int>(reinterpret_cast<intptr_t>(d)); }
void gbm_device_destroy(gbm_device *) {}
gbm_bo *gbm_bo_create(gbm_device *, uint32_t w, uint32_t h, uint32_t, uint32_t) { return new gbm_bo{w, h}; }
void gbm_bo_destroy(gbm_bo *b) {
  if (b->gone)
    b->gone(b, b->user);
  delete b;
}
gbm_device *gbm_bo_get_device(gbm_bo *) { return nullptr; }
uint32_t gbm_bo_get_width(gbm_bo *b) { return b->w; }
uint32_t gbm_bo_get_height(gbm_bo *b) { return b->h; }
uint32_t gbm_bo_get_stride(gbm_bo *b) { return b->w * 4; }
uint32_t gbm_bo_get_offset(gbm_bo *, int) { return 0; }
uint32_t gbm_bo_get_format(gbm_bo *) { return GBM_FORMAT_XRGB8888; }
gbm_bo_handle gbm_bo_get_handle(gbm_bo *) { return {.u32 = 1}; }
void *gbm_bo_get_user_data(gbm_bo *b) { return b->user; }
void gbm_bo_set_user_data(gbm_bo *b, void *u, void (*gone)(gbm_bo *, void *)) { b->user = u, b->gone = gone; }
gbm_surface *gbm_surface_create(gbm_device *, uint32_t w, uint32_t h, uint32_t, uint32_t) {
  auto *s = new gbm_surface{w, h, {}, {}};
  for (int i = 0; i < 4; i++)
    s->all.push_back(new gbm_bo{w, h});
  return s->free = s->all, s;
}
void gbm_surface_destroy(gbm_surface *s) {
  for (gbm_bo *b : s->all)
    gbm_bo_destroy(b);
  delete s;
}
gbm_bo *gbm_surface_lock_front_buffer(gbm_surface *s) {
  if (s->free.empty())
    return nullptr;
  gbm_bo *b = s->free.back();
  return s->free.pop_back(), b;
}
void gbm_surface_release_buffer(gbm_surface *s, gbm_bo *b) { s->free.push_back(b); }
EGLBoolean eglSwapBuffers(EGLDisplay, EGLSurface) { return EGL_TRUE; }
}

namespace fpv {
double now_s() { return 1000; }
double steady_s() { return 1000; }
double boot_s() { return 1000; }
const char *raise_priority() { return ""; }
Panel::Panel() {}
Panel::~Panel() {}
std::vector<unsigned> Panel::read(double) { return {}; }
void Window::Impl::key(uint32_t, bool, const char *, bool) {}
} // namespace fpv

// ---- the tests

namespace {

using namespace fpv;
int g_fail = 0;
void check(bool ok, const std::string &what) {
  std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
  g_fail += !ok;
}

// A maker of pictures with a few buffers, each free again once nobody holds its picture
struct Maker {
  uint32_t format;
  int w, h;
  struct B {
    int fd;
    bool held = false;
  };
  std::vector<std::shared_ptr<B>> all;
  Maker(uint32_t f, int width, int height) : format(f), w(width), h(height) {}
  ~Maker() {
    for (const auto &b : all)
      close(b->fd);
  }
  std::shared_ptr<GpuFrame> picture() {
    std::shared_ptr<B> b;
    for (const auto &x : all)
      if (!x->held)
        b = x;
    if (!b)
      b = all.emplace_back(std::make_shared<B>(B{memfd_create("picture", MFD_CLOEXEC)}));
    b->held = true;
    auto f = std::make_shared<GpuFrame>();
    f->fd = b->fd, f->width = w, f->height = h, f->format = format;
    f->stride = static_cast<uint32_t>(format == kNv12 ? w + 64 : 4 * w);
    if (format == kNv12)
      f->uv_stride = f->stride, f->uv_offset = f->stride * static_cast<uint32_t>(h + 8);
    f->hold = std::shared_ptr<void>(b.get(), [b](void *) { b->held = false; });
    return f;
  }
  int held() const { return static_cast<int>(std::count_if(all.begin(), all.end(), [](const auto &b) { return b->held; })); }
};

Shown nth(uint64_t n) { return {n, 1, 2, 3, 4, 0, false, false}; }
bool put(Kms &k, Maker &m, uint64_t n) { // (the picture is given away whole)
  return k.layer_put(m.picture(), nth(n));
}
uint32_t on_layer() { return static_cast<uint32_t>(at(kVideo, "FB_ID")); }

} // namespace

int main() {
  Settings s;
  auto *p = new Window::Impl; // (left as it is)
  p->vsync = p->fullscreen = true, p->s = &s;
  std::vector<uint64_t> shown;
  const std::function<void(const Shown &)> report = [&](const Shown &f) { shown.push_back(f.seq); };
  p->shown = &report;
  {
    Kms k(*p);
    check(k.under == kVideo && k.layer(), "the plane that takes NV12 is the layer, not the first that takes R G B");
    Maker m(kNv12, 1920, 1080);
    const int before = g.made;
    k.layer_at(0, 0, 1920, 1080);
    check(put(k, m, 1) && m.held() == 1, "a picture is taken, and held");
    refresh(k);
    check(g.fbs[on_layer()].format == kNv12 && at(kVideo, "SRC_W") == 1920 << 16 && at(kVideo, "CRTC_W") == 1920 && at(kVideo, "CRTC_ID") == kCrtc, "it is on the screen, in its place");
    check(at(kVideo, "zpos") == 0 && at(kWindow, "zpos") == 1, "under the window");
    check(at(kVideo, "COLOR_ENCODING") == 1 && at(kVideo, "COLOR_RANGE") == 0, "BT.709, 16 to 235");
    check(shown == std::vector<uint64_t>{1}, "and reported");
    g.now[id(kVideo, "zpos")] = 1, g.now[id(kWindow, "zpos")] = 0; // (as a driver does with another screen)
    put(k, m, 2);
    check(m.held() == 2, "the next one on its way, the first still on the screen: both held");
    put(k, m, 3), put(k, m, 4), put(k, m, 5);
    check(m.held() == 3, "those that a newer one overtook are free at once");
    refresh(k);
    check(m.held() == 2 && at(kVideo, "zpos") == 0 && at(kWindow, "zpos") == 1, "after the refresh the first is free; the order is right again");
    refresh(k);
    check(m.held() == 1 && shown == std::vector<uint64_t>{1, 2, 5}, "the newest went up, the overtaken never");
    for (uint64_t n = 6; n < 200; n++)
      put(k, m, n), refresh(k);
    check(g.made - before == static_cast<int>(m.all.size()) && m.all.size() <= 4, "a framebuffer for each buffer, once: " + std::to_string(g.made - before));
    check(g.handles.empty(), "no handle is left open");
    // the decoder anew: other buffers, the old ones' memory does not stay
    Maker m2(kNv12, 1280, 720);
    for (uint64_t n = 200; n < 240; n++)
      put(k, m2, n), refresh(k);
    check(static_cast<size_t>(std::count_if(g.fbs.begin(), g.fbs.end(), [](const auto &f) { return f.second.format == kNv12; })) == m2.all.size() && m.held() == 0, "another decoder's buffers: those of the one before are let go");
    // small, in the menu, and the picture that is there goes with it
    k.layer_at(40, 701, 401, 225);
    k.swap(nullptr), refresh(k);
    check(at(kVideo, "CRTC_X") == 40 && at(kVideo, "CRTC_Y") == 700 && at(kVideo, "CRTC_W") == 400 && at(kVideo, "CRTC_H") == 224, "to the menu's preview with the window's next drawing");
    // smaller than the display can
    const uint64_t window = at(kWindow, "FB_ID");
    k.layer_at(40, 700, 100, 56);
    k.swap(nullptr);
    refresh(k);
    check(at(kWindow, "FB_ID") != window && at(kVideo, "CRTC_W") == 400, "a size the display refuses: the window goes up without it");
    check(!put(k, m2, 240) && m2.held() == 1, "and it is said, the picture not kept");
    k.layer_at(0, 0, 1920, 1080);
    check(put(k, m2, 241), "in another size again");
    refresh(k);
    check(at(kVideo, "CRTC_W") == 1920, "... it is there");
    // hidden
    put(k, m2, 242), refresh(k);
    k.layer_at(0, 0, 0, 0);
    check(m2.held() == 1, "hiding: held until it is off the screen");
    k.swap(nullptr), refresh(k); // (the window's drawing in its place)
    check(on_layer() == 0 && m2.held() == 0 && std::none_of(g.fbs.begin(), g.fbs.end(), [](const auto &f) { return f.second.format == kNv12; }), "hidden: nothing is held, no framebuffer kept");
    put(k, m2, 243), refresh(k);
    check(on_layer() == 0, "one that comes meanwhile is not seen");
    // a game's pictures, R G B X
    Maker game(kXbgr, 720, 576);
    k.layer_at(240, 0, 1440, 1080);
    for (uint64_t n = 300; n < 310; n++)
      put(k, game, n), refresh(k);
    check(g.fbs[on_layer()].format == kXbgr && at(kVideo, "CRTC_X") == 240 && game.held() == 1, "R G B X in the same way");
    const auto tiled = game.picture();
    tiled->modifier = 1;
    check(!k.layer_put(tiled, nth(310)), "not one that is not row by row");
    // analog pictures after it, in the layer's own buffers
    bool room = true;
    for (uint64_t n = 400; n < 410; n++)
      room &= k.back(720, 576) != nullptr, k.done(n, 1, 2, 3), k.layer_show(), refresh(k);
    check(room && game.held() == 1 && shown.back() == 409, "analog pictures take its place"); // (1: the tiled one)
    // ... recorded: each lent in its buffer, which is not drawn into while it is held; four at the most, and the screen goes on
    {
      std::vector<std::shared_ptr<GpuFrame>> held;
      std::set<uint8_t *> theirs;
      std::set<off_t> of;
      bool all = true, apart = true;
      for (uint64_t n = 410; n < 430; n++) {
        uint8_t *to = k.back(720, 576);
        apart &= to && !theirs.contains(to);
        k.done(n, 1, 2, 3);
        if (auto f = k.lend())
          of.insert(lseek(f->fd, 0, SEEK_END)), held.push_back(f), theirs.insert(to), all &= f->fd >= 0 && f->width == 720 && f->height == 576 && f->stride == 2880 && f->format == kXbgr;
        k.layer_show(), refresh(k), all &= shown.back() == n;
      }
      check(held.size() == 4 && theirs.size() == 4 && of.size() == 4 && all && apart, "recorded: four lent, none of them drawn into, and the screen has every picture");
      held.erase(held.begin());
      k.back(720, 576), k.done(430, 1, 2, 3);
      check(k.lend() != nullptr, "one given back: the next is lent");
    }
    put(k, game, 500), refresh(k);
    // another mode
    check(k.set_mode(1280, 720, 0) && on_layer() == 0 && game.held() == 1, "another mode: nothing is held");
    k.layer_at(0, 0, 1280, 720), put(k, game, 501), refresh(k);
    check(on_layer() != 0 && at(kVideo, "CRTC_W") == 1280, "and on again in it");
    put(k, game, 502);
    refresh(k), refresh(k);
    // another mode while pictures come in at every refresh
    const auto analog = [&](int h, uint64_t n) {
      const bool room = k.back(720, h) != nullptr;
      if (room)
        k.done(n, 1, 2, 3);
      return room;
    };
    uint64_t n = 600;
    g.meanwhile = [&] { analog(576, n++); };
    analog(576, n++), k.layer_show();
    check(g.pending && k.set_mode(1920, 1080, 0) && !g.pending, "another mode, although pictures come all the time");
    g.meanwhile = nullptr;
    // the first picture waits for the window's drawing, which says where
    for (const bool own : {false, true}) {
      k.layer_at(0, 0, 0, 0), refresh(k);
      const uint64_t window = at(kWindow, "FB_ID");
      if (own)
        put(k, game, 700);
      else
        analog(576, 700), k.layer_show();
      check(!g.pending, "a first picture: not before the window has room for it");
      k.layer_at(240, 0, 1440, 1080), k.swap(nullptr), refresh(k);
      check(on_layer() != 0 && at(kWindow, "FB_ID") != window && shown.back() == 700, "... then both at the same refresh");
      refresh(k);
    }
    // hidden: not before the window's picture is there
    k.layer_at(0, 0, 0, 0), refresh(k);
    check(!g.pending && on_layer() != 0, "hidden: the picture stays until the window has one in its place");
    k.swap(nullptr), refresh(k);
    check(on_layer() == 0, "... then it goes with it");
    k.layer_at(240, 0, 1440, 1080), analog(576, 750), k.layer_show(), refresh(k);
    // a display that refuses the analog pictures' layer
    g.refuse = true;
    const uint64_t last = at(kWindow, "FB_ID");
    analog(576, 800), k.swap(nullptr), refresh(k);
    check(at(kWindow, "FB_ID") != last, "the layer refused: the window goes up alone");
    check(!analog(576, 801) && analog(480, 801), "the decoder gets no room there any more, for that size");
    g.refuse = false;
    k.layer_at(0, 0, 0, 0), refresh(k);
    check(!analog(576, 802), "... nor once it is hidden: it would begin anew each time");
    check(k.set_mode(1280, 720, 0) && analog(576, 803), "in another mode again");
    check(!g.bad, "no framebuffer went while it was on the screen");
  }
  g = {};
  g.nv12 = false;
  {
    Kms k(*p);
    Maker m(kNv12, 1920, 1080), game(kXrgb, 720, 480);
    k.layer_at(0, 0, 1920, 1080);
    check(k.layer() && !put(k, m, 1) && m.held() == 0, "no plane for NV12: said, not held");
    check(put(k, game, 2), "but a game's picture is taken");
    refresh(k);
  }
  g = {};
  {
    screen_mm = 0;
    Kms k(*p);
    asked_screen = 0;
    double t = k.look_at;
    for (int i = 0; i < 100 && k.look_at > 0; i++)
      k.look(t = k.look_at, false);
    check(asked_screen == Kms::kAsks && k.look_at == 0, "a screen that never says what it is: asked ten times, then left alone: " + std::to_string(asked_screen));
    k.look(t, true);
    check(k.look_at > t, "until something is plugged in");
    screen_mm = 500;
    k.look(k.look_at, false);
    check(k.known && k.look_at == 0, "and then it has said it");
  }
  return g_fail != 0;
}
