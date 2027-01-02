// SPDX-License-Identifier: GPL-2.0-only
// A stand-in for Rockchip's MPP (src/mpp_api.h), as strict as that is where it matters: no picture before the buffers are given to it and not
// before one is free, each in order, and its buffers outlive the decoder while one is held. A "frame" is made by mpp_test.cpp: its last three
// bytes are the width and the height, each / 16, and 'x' where nothing is to come of it.
// Its encoder gives a black picture of 64 x 64 for each, whatever is in it, and notes what it was given; a first byte of 0xee it fails at,
// and of 0xef as MPP does where the chip fails: no error, and a packet with nothing in it.
#include <sys/mman.h>
#include <unistd.h>

#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <list>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "../src/mpp_api.h"

namespace {

std::mutex m;
std::condition_variable cv;

struct Buf {
  int fd;
  size_t size;
  bool used = false, imported = false;
  void *at = nullptr;
};
struct Grp {
  std::list<Buf> all;
  bool put = false;
};
struct Pkt {
  const uint8_t *data;
  size_t size;
  int64_t pts = -1;
  std::vector<uint8_t> own = {}; // (the encoder's)
};
struct Frm {
  int w = 0, h = 0;
  int64_t pts = 0;
  Grp *g = nullptr;
  Buf *b = nullptr;
  bool change = false;
  int stride = 0, lines = 0, format = 0;
};
struct Dec {
  mpp::Api api{};
  bool split = true, error = false, now = false, init = false, changing = false;
  int64_t in_ms = 0, out_ms = 0;
  Grp *g = nullptr;
  int w = 0, h = 0;
  struct In {
    int w, h;
    int64_t pts;
  };
  std::deque<In> in;
  std::map<std::string, int> cfg; // (an encoder's)
  bool each = false, encoder = false;
  int coded = 0;
};

// What the encoder had last
struct {
  int pictures = 0, first = -1, stride = 0, format = 0, width = 0, height = 0, fps = 0, last = -1;
} had;
// What the test asks about
struct {
  int decoders = 0, frames = 0, buffers = 0, groups = 0, packets = 0;
} live;

std::vector<uint8_t> black() { // (x265's: VPS, SPS, PPS, a picture to start from)
  std::vector<uint8_t> v;
  for (const char *h : {"40010c01ffff0408000003009fa800000300003fba0240", "4201010408000003009fa800000300003fa020810596e92930bffc00040005a830303020000003002000000641",
                        "4401c0718112", "2801ac1ae0f06b10cffe261358573b479f80"})
    for (v.insert(v.end(), {0, 0, 0, 1}); *h; h += 2)
      v.push_back(static_cast<uint8_t>(std::stoi(std::string(h, 2), nullptr, 16)));
  return v;
}

int encode(mpp::Ctx c, mpp::Frame p) {
  std::lock_guard l(m);
  auto *d = static_cast<Dec *>(c);
  auto *f = static_cast<Frm *>(p);
  if (!d->encoder || !d->each || !f->b || f->w != d->cfg["prep:width"] || f->h != d->cfg["prep:height"] || f->stride != d->cfg["prep:hor_stride"] || f->lines != d->cfg["prep:ver_stride"] ||
      f->format != d->cfg["prep:format"] || f->b->size < static_cast<size_t>(f->stride) * f->h)
    return -3;
  uint8_t first = 0, last = 0;
  if (pread(f->b->fd, &first, 1, 0) != 1 || pread(f->b->fd, &last, 1, static_cast<off_t>(f->stride) * f->h - 1) != 1 || first == 0xee)
    return -4;
  had = {had.pictures + 1, first, f->stride, f->format, f->w, f->h, d->cfg["rc:fps_in_num"], last};
  return d->coded++, 0;
}
int coded(mpp::Ctx c, mpp::Packet *out) {
  std::lock_guard l(m);
  auto *d = static_cast<Dec *>(c);
  if (d->coded == 0)
    return -8;
  return d->coded--, live.packets++, *out = new Pkt{nullptr, 0, -1, had.first == 0xef ? std::vector<uint8_t>{} : black()}, 0;
}

void free_unused(Grp *g) {
  g->all.remove_if([](const Buf &b) {
    if (!b.used)
      close(b.fd), live.buffers--;
    return !b.used;
  });
}

int put(mpp::Ctx c, mpp::Packet p) {
  std::unique_lock l(m);
  auto *d = static_cast<Dec *>(c);
  auto *k = static_cast<Pkt *>(p);
  const uint8_t *e = k->data + k->size;
  if (!cv.wait_for(l, std::chrono::milliseconds(d->in_ms), [&] { return d->in.size() < 4; }))
    return mpp::kBufferFull;
  if (e[-1] != 'x') // (it comes to nothing)
    d->in.push_back({e[-3] * 16, e[-2] * 16, k->pts});
  cv.notify_all();
  return 0;
}

int get(mpp::Ctx c, mpp::Frame *out) {
  std::unique_lock l(m);
  auto *d = static_cast<Dec *>(c);
  *out = nullptr;
  if (!cv.wait_for(l, std::chrono::milliseconds(d->out_ms), [&] { return !d->in.empty() && !d->changing && d->init && !d->split; }))
    return -8;
  const Dec::In i = d->in.front();
  if (i.w != d->w || i.h != d->h) {
    d->w = i.w, d->h = i.h, d->changing = true;
    live.frames++;
    *out = new Frm{i.w, i.h, i.pts, nullptr, nullptr, true};
    return 0;
  }
  if (!d->g || !d->error) // (the real one waits; and it leaves out all that has no keyframe before it)
    return -8;
  d->in.pop_front();
  const size_t size = static_cast<size_t>(i.w + 64) * i.h * 3 / 2;
  Buf *b = nullptr;
  for (Buf &x : d->g->all)
    if (!x.used && x.size == size)
      b = &x;
  if (!b)
    live.buffers++, b = &d->g->all.emplace_back(Buf{memfd_create("picture", MFD_CLOEXEC), size});
  b->used = true;
  live.frames++;
  *out = new Frm{i.w, i.h, i.pts, d->g, b};
  cv.notify_all();
  return 0;
}

int control(mpp::Ctx c, int cmd, void *v) {
  std::lock_guard l(m);
  auto *d = static_cast<Dec *>(c);
  const auto u = [&] { return *static_cast<uint32_t *>(v); };
  switch (cmd) {
  case mpp::kSetParserSplitMode: return d->init ? -1 : (d->split = u(), 0); // (before it starts)
  case mpp::kSetDisableError: d->error = u(); break;
  case mpp::kSetImmediateOut: d->now = u(); break;
  case mpp::kSetInputTimeout: d->in_ms = *static_cast<int64_t *>(v); break;
  case mpp::kSetOutputTimeout: d->out_ms = *static_cast<int64_t *>(v); break;
  case mpp::kSetExtBufGroup: d->g = static_cast<Grp *>(v); break;
  case mpp::kSetInfoChangeReady: d->changing = false; break;
  case mpp::kSetEncCfg: d->cfg = *static_cast<std::map<std::string, int> *>(v); break;
  case mpp::kSetHeaderMode: d->each = *static_cast<int *>(v) == mpp::kHeaderEachIdr; break;
  default: return -1;
  }
  cv.notify_all();
  return 0;
}

} // namespace

extern "C" {
int fake_live(int what) {
  std::lock_guard l(m);
  return what == 0 ? live.decoders : what == 1 ? live.frames : what == 2 ? live.buffers : what == 3 ? live.groups : live.packets;
}
int mpp_create(mpp::Ctx *c, mpp::Api **a) {
  std::lock_guard l(m);
  auto *d = new Dec;
  d->api.decode_put_packet = put, d->api.decode_get_frame = get, d->api.control = control, d->api.encode_put_frame = encode, d->api.encode_get_packet = coded;
  live.decoders++;
  return *c = d, *a = &d->api, 0;
}
int fake_had(int what) {
  std::lock_guard l(m);
  const int all[] = {had.pictures, had.first, had.stride, had.format, had.width, had.height, had.fps, had.last};
  return all[what];
}
int slow_ms = 0; // an encoder's start
int fake_slow(int ms) { return slow_ms = ms; }
int mpp_init(mpp::Ctx c, int type, int coding) {
  if (type == mpp::kEncoder)
    usleep(static_cast<unsigned>(slow_ms) * 1000);
  static_cast<Dec *>(c)->encoder = type == mpp::kEncoder;
  return (type != mpp::kDecoder && type != mpp::kEncoder) || coding != mpp::kHevc ? -1 : (static_cast<Dec *>(c)->init = true, 0);
}
int mpp_enc_cfg_init(mpp::EncCfg *c) { return *c = new std::map<std::string, int>, 0; }
int mpp_enc_cfg_deinit(mpp::EncCfg c) { return delete static_cast<std::map<std::string, int> *>(c), 0; }
int mpp_enc_cfg_set_s32(mpp::EncCfg c, const char *name, int32_t v) { return (*static_cast<std::map<std::string, int> *>(c))[name] = v, 0; }
int mpp_frame_init(mpp::Frame *f) {
  std::lock_guard l(m);
  return live.frames++, *f = new Frm{}, 0;
}
void mpp_frame_set_width(mpp::Frame f, uint32_t v) { static_cast<Frm *>(f)->w = static_cast<int>(v); }
void mpp_frame_set_height(mpp::Frame f, uint32_t v) { static_cast<Frm *>(f)->h = static_cast<int>(v); }
void mpp_frame_set_hor_stride(mpp::Frame f, uint32_t v) { static_cast<Frm *>(f)->stride = static_cast<int>(v); }
void mpp_frame_set_ver_stride(mpp::Frame f, uint32_t v) { static_cast<Frm *>(f)->lines = static_cast<int>(v); }
void mpp_frame_set_fmt(mpp::Frame f, int v) { static_cast<Frm *>(f)->format = v; }
void mpp_frame_set_buffer(mpp::Frame f, mpp::Buffer b) { static_cast<Frm *>(f)->b = static_cast<Buf *>(b); }
void *mpp_packet_get_pos(mpp::Packet p) { return static_cast<Pkt *>(p)->own.data(); }
size_t mpp_packet_get_length(mpp::Packet p) { return static_cast<Pkt *>(p)->own.size(); }
int mpp_buffer_get_with_tag(mpp::Group g, mpp::Buffer *b, size_t size, const char *, const char *) {
  std::lock_guard l(m);
  const int fd = memfd_create("picture", MFD_CLOEXEC);
  return live.buffers++, *b = &static_cast<Grp *>(g)->all.emplace_back(Buf{fd, size, true}), ftruncate(fd, static_cast<off_t>(size));
}
int mpp_buffer_import_with_tag(mpp::Group, mpp::BufferInfo *i, mpp::Buffer *b, const char *, const char *) {
  std::lock_guard l(m);
  return live.buffers++, *b = new Buf{dup(i->fd), i->size, false, true}, i->type == mpp::kExtDma ? 0 : -1;
}
void *mpp_buffer_get_ptr_with_caller(mpp::Buffer p, const char *) {
  auto *b = static_cast<Buf *>(p);
  if (!b->at)
    b->at = mmap(nullptr, b->size, PROT_READ | PROT_WRITE, MAP_SHARED, b->fd, 0);
  return b->at;
}
int mpp_buffer_put_with_caller(mpp::Buffer p, const char *) {
  std::lock_guard l(m);
  auto *b = static_cast<Buf *>(p);
  if (b->at)
    munmap(b->at, b->size), b->at = nullptr;
  if (b->imported)
    return close(b->fd), live.buffers--, delete b, 0;
  return b->used = false, 0;
}
int mpp_destroy(mpp::Ctx c) {
  std::lock_guard l(m);
  delete static_cast<Dec *>(c);
  return live.decoders--, 0;
}
int mpp_packet_init(mpp::Packet *p, void *data, size_t size) { std::lock_guard l(m); return live.packets++, *p = new Pkt{static_cast<uint8_t *>(data), size}, 0; }
int mpp_packet_deinit(mpp::Packet *p) { std::lock_guard l(m); return live.packets--, delete static_cast<Pkt *>(*p), *p = nullptr, 0; }
void mpp_packet_set_pts(mpp::Packet p, int64_t pts) { static_cast<Pkt *>(p)->pts = pts; }
int mpp_frame_deinit(mpp::Frame *p) {
  std::lock_guard l(m);
  auto *f = static_cast<Frm *>(*p);
  if (f->g) {
    f->b->used = false;
    if (f->g->put) {
      free_unused(f->g);
      if (f->g->all.empty())
        delete f->g, live.groups--;
    }
  }
  delete f, *p = nullptr;
  live.frames--;
  return 0;
}
uint32_t mpp_frame_get_width(mpp::Frame f) { return static_cast<uint32_t>(static_cast<Frm *>(f)->w); }
uint32_t mpp_frame_get_height(mpp::Frame f) { return static_cast<uint32_t>(static_cast<Frm *>(f)->h); }
uint32_t mpp_frame_get_hor_stride(mpp::Frame f) { return static_cast<uint32_t>(static_cast<Frm *>(f)->w + 64); }
uint32_t mpp_frame_get_ver_stride(mpp::Frame f) { return static_cast<uint32_t>(static_cast<Frm *>(f)->h + 8); }
int mpp_frame_get_fmt(mpp::Frame) { return 0; }
int mpp_frame_get_color_range(mpp::Frame) { return mpp::kRangeFull; }
int mpp_frame_get_colorspace(mpp::Frame) { return mpp::kSpcUnknown; }
int64_t mpp_frame_get_pts(mpp::Frame f) { return static_cast<Frm *>(f)->pts; }
uint32_t mpp_frame_get_info_change(mpp::Frame f) { return static_cast<Frm *>(f)->change; }
mpp::Buffer mpp_frame_get_buffer(mpp::Frame f) { return static_cast<Frm *>(f)->b; }
int mpp_buffer_get_fd_with_caller(mpp::Buffer b, const char *) { return static_cast<Buf *>(b)->fd; }
int mpp_buffer_group_get(mpp::Group *g, int type, int mode, const char *, const char *) {
  std::lock_guard l(m);
  live.groups++;
  return *g = new Grp, type == mpp::kDrm && mode == mpp::kInternal ? 0 : -1;
}
int mpp_buffer_group_clear(mpp::Group g) {
  std::lock_guard l(m);
  return free_unused(static_cast<Grp *>(g)), 0;
}
int mpp_buffer_group_put(mpp::Group p) {
  std::lock_guard l(m);
  auto *g = static_cast<Grp *>(p);
  g->put = true, free_unused(g);
  if (g->all.empty())
    delete g, live.groups--;
  return 0;
}
}
