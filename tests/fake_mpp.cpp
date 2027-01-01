// SPDX-License-Identifier: GPL-2.0-only
// A stand-in for Rockchip's MPP (src/mpp_api.h), as strict as that is where it matters: no picture before the buffers are given to it and not
// before one is free, each in order, and its buffers outlive the decoder while one is held. A "frame" is made by mpp_test.cpp: its last three
// bytes are the width and the height, each / 16, and 'x' where nothing is to come of it.
#include <sys/mman.h>
#include <unistd.h>

#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <list>
#include <mutex>

#include "../src/mpp_api.h"

namespace {

std::mutex m;
std::condition_variable cv;

struct Buf {
  int fd;
  size_t size;
  bool used = false;
};
struct Grp {
  std::list<Buf> all;
  bool put = false;
};
struct Pkt {
  const uint8_t *data;
  size_t size;
  int64_t pts = -1;
};
struct Frm {
  int w, h;
  int64_t pts;
  Grp *g = nullptr;
  Buf *b = nullptr;
  bool change = false;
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
};
// What the test asks about
struct {
  int decoders = 0, frames = 0, buffers = 0, groups = 0;
} live;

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
  default: return -1;
  }
  cv.notify_all();
  return 0;
}

} // namespace

extern "C" {
int fake_live(int what) {
  std::lock_guard l(m);
  return what == 0 ? live.decoders : what == 1 ? live.frames : what == 2 ? live.buffers : live.groups;
}
int mpp_create(mpp::Ctx *c, mpp::Api **a) {
  std::lock_guard l(m);
  auto *d = new Dec;
  d->api.decode_put_packet = put, d->api.decode_get_frame = get, d->api.control = control;
  live.decoders++;
  return *c = d, *a = &d->api, 0;
}
int mpp_init(mpp::Ctx c, int type, int coding) { return type != mpp::kDecoder || coding != mpp::kHevc ? -1 : (static_cast<Dec *>(c)->init = true, 0); }
int mpp_destroy(mpp::Ctx c) {
  std::lock_guard l(m);
  delete static_cast<Dec *>(c);
  return live.decoders--, 0;
}
int mpp_packet_init(mpp::Packet *p, void *data, size_t size) { return *p = new Pkt{static_cast<uint8_t *>(data), size}, 0; }
int mpp_packet_deinit(mpp::Packet *p) { return delete static_cast<Pkt *>(*p), *p = nullptr, 0; }
void mpp_packet_set_pts(mpp::Packet p, int64_t pts) { static_cast<Pkt *>(p)->pts = pts; }
int mpp_frame_deinit(mpp::Frame *p) {
  std::lock_guard l(m);
  auto *f = static_cast<Frm *>(*p);
  if (f->b) {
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
