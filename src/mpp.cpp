// SPDX-License-Identifier: GPL-2.0-only
// How MPP is set up and read is waybeam-hub's (src/pixelpilot/video_decoder.c there). Other than there: the frames come whole, so MPP need not
// look for where one ends, which it only knows once the next one begins (a whole frame later); and the buffers are MPP's own, which the display takes one by one.
#include "mpp.h"

#include <dlfcn.h>
#include <unistd.h>

#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <string>
#include <utility>

#include "mpp_api.h"

#ifndef FPVNOW_MPP_DEVICE // (the test has its own)
#define FPVNOW_MPP_DEVICE "/dev/mpp_service"
#define FPVNOW_MPP_LIBRARY "librockchip_mpp.so.1"
#endif

namespace fpv {

const char *raise_priority(); // (decode.h)

struct MppDecoder::Calls : mpp::Api {};

namespace {

using namespace mpp; // (for MPP_FUNCTIONS)

// The library's functions; it stays loaded: pictures can outlive their decoder
struct Library {
#define X(result, name, arguments) result(*name) arguments = nullptr;
  MPP_FUNCTIONS(X)
  MPP_ENCODER_FUNCTIONS(X)
#undef X
  std::string why, why_no_encoder; // not usable
  Library() {
    void *so = dlopen(FPVNOW_MPP_LIBRARY, RTLD_NOW | RTLD_LOCAL);
    if (!so) {
      const char *e = dlerror();
      why = e ? e : FPVNOW_MPP_LIBRARY " is missing";
      return;
    }
#define X(result, name, arguments)                                                          \
  if (!(name = reinterpret_cast<decltype(name)>(dlsym(so, #name))))                         \
    why = FPVNOW_MPP_LIBRARY " has no " #name;
    MPP_FUNCTIONS(X)
#undef X
#define X(result, name, arguments)                                                          \
  if (!(name = reinterpret_cast<decltype(name)>(dlsym(so, #name))))                         \
    why_no_encoder = FPVNOW_MPP_LIBRARY " has no " #name;
    MPP_ENCODER_FUNCTIONS(X)
#undef X
    if (auto *level = reinterpret_cast<void (*)(int)>(dlsym(so, "mpp_set_log_level"))) // (else a line for each frame with a loss)
      level(mpp::kLogFatal);
  }
};
const Library &lib() {
  static const Library l;
  return l;
}

constexpr int64_t kOutMs = 50; // (the thread looks at _stop this often)
constexpr int64_t kInMs = 20;  // (so long a frame waits for room: there is some for four)
constexpr int64_t kEncodeMs = 500; // (the encoder: a picture takes a few)
constexpr int kBitrate = 8'000'000; // as recorder.cpp has it elsewhere

} // namespace

bool MppDecoder::there() {
  if (access(FPVNOW_MPP_DEVICE, R_OK | W_OK) != 0)
    return false;
  static const bool usable = [] {
    std::fprintf(stderr, "H.265 by Rockchip's MPP%s%s\n", lib().why.empty() ? "" : ": not possible: ", lib().why.c_str());
    return lib().why.empty();
  }();
  return usable;
}

std::shared_ptr<MppDecoder> MppDecoder::open(Sink sink, std::string &why) {
  if (why = lib().why; !why.empty())
    return nullptr;
  std::shared_ptr<MppDecoder> d(new MppDecoder);
  d->_sink = std::move(sink);
  mpp::Api *api = nullptr;
  if (lib().mpp_create(&d->_ctx, &api) != mpp::kOk || !api)
    return why = "MPP gives no decoder", nullptr;
  d->_call = static_cast<Calls *>(api);
  const auto set = [&](int what, auto value, const char *name) {
    if (const int rc = api->control(d->_ctx, what, &value); rc != mpp::kOk && why.empty())
      why = std::string("MPP refuses ") + name + " (" + std::to_string(rc) + ")";
  };
  set(mpp::kSetParserSplitMode, uint32_t{0}, "whole frames");
  if (const int rc = lib().mpp_init(d->_ctx, mpp::kDecoder, mpp::kHevc); rc != mpp::kOk)
    return why = "MPP does not start for H.265 (" + std::to_string(rc) + ")", nullptr;
  // Without this nothing would come before a keyframe, and the camera sends none; and a picture with a loss would be left out
  set(mpp::kSetDisableError, uint32_t{1}, "pictures with a loss");
  set(mpp::kSetImmediateOut, uint32_t{1}, "pictures at once");
  set(mpp::kSetOutputTimeout, kOutMs, "the wait for a picture");
  set(mpp::kSetInputTimeout, kInMs, "the wait for room");
  // (a group of our own: MPP's would have the processor's cache looked after for each picture, and it reads none of them)
  if (lib().mpp_buffer_group_get(&d->_buffers, mpp::kDrm, mpp::kInternal, "fpvnow", __func__) != mpp::kOk)
    why = "no buffers from MPP";
  if (!why.empty())
    return nullptr;
  d->_thread = std::thread(&MppDecoder::run, d.get());
  return d;
}

MppDecoder::~MppDecoder() {
  _stop = true;
  if (_thread.joinable())
    _thread.join();
  if (_ctx)
    lib().mpp_destroy(_ctx);
  if (_buffers) // (after the decoder; those still held are freed with their pictures)
    lib().mpp_buffer_group_put(_buffers);
}

bool MppDecoder::put(const uint8_t *data, size_t size, uint64_t n, std::string &why) {
  mpp::Packet p = nullptr;
  if (lib().mpp_packet_init(&p, const_cast<uint8_t *>(data), size) != mpp::kOk) // (it is copied below)
    return why = "MPP took no frame", false;
  lib().mpp_packet_set_pts(p, static_cast<int64_t>(n)); // (a number and not a time: from times MPP makes a pace of its own, +38 ms in waybeam-hub)
  const int rc = _call->decode_put_packet(_ctx, p);
  lib().mpp_packet_deinit(&p);
  if (rc != mpp::kOk && rc != mpp::kBufferFull)
    return why = "MPP took no frame (" + std::to_string(rc) + ")", false;
  return true;
}

void MppDecoder::run() {
  raise_priority();
  while (!_stop) {
    mpp::Frame f = nullptr;
    if (_call->decode_get_frame(_ctx, &f) != mpp::kOk || !f) {
      usleep(1000); // (none within the wait, or a library that does not wait)
      continue;
    }
    if (lib().mpp_frame_get_info_change(f)) { // the first one, or another size: no picture, but it waits for buffers
      std::fprintf(stderr, "H.265 by MPP: %ux%u, lines of %u bytes, %u of them\n", lib().mpp_frame_get_width(f), lib().mpp_frame_get_height(f),
                   lib().mpp_frame_get_hor_stride(f), lib().mpp_frame_get_ver_stride(f));
      lib().mpp_buffer_group_clear(_buffers);
      _call->control(_ctx, mpp::kSetExtBufGroup, _buffers);
      _call->control(_ctx, mpp::kSetInfoChangeReady, nullptr);
      lib().mpp_frame_deinit(&f);
      continue;
    }
    picture(f);
  }
}

// (one with a loss in it, as it is: errinfo is not asked for)
void MppDecoder::picture(void *frame) {
  const std::shared_ptr<void> hold(frame, [](void *p) { lib().mpp_frame_deinit(&p); });
  const mpp::Buffer b = lib().mpp_frame_get_buffer(frame);
  if (!b)
    return;
  if (const int format = lib().mpp_frame_get_fmt(frame); (format & mpp::kFormatMask) != mpp::kYuv420sp) {
    if (!std::exchange(_told, true))
      std::fprintf(stderr, "H.265 by MPP: pictures of format %#x, not NV12: not shown\n", static_cast<unsigned>(format));
    return;
  }
  auto f = std::make_shared<GpuFrame>();
  f->fd = lib().mpp_buffer_get_fd_with_caller(b, __func__);
  f->width = static_cast<int>(lib().mpp_frame_get_width(frame)), f->height = static_cast<int>(lib().mpp_frame_get_height(frame));
  f->format = kNv12;
  f->stride = f->uv_stride = lib().mpp_frame_get_hor_stride(frame);
  f->uv_offset = f->stride * lib().mpp_frame_get_ver_stride(frame);
  const int space = lib().mpp_frame_get_colorspace(frame);
  f->bt601 = space == mpp::kSpcBt470bg || space == mpp::kSpcSmpte170m || (space == mpp::kSpcUnknown && f->height <= 576); // (not said: as GStreamer takes it)
  f->full_range = lib().mpp_frame_get_color_range(frame) == mpp::kRangeFull;
  f->hold = hold;
  _sink(std::move(f), static_cast<uint64_t>(lib().mpp_frame_get_pts(frame)));
}

bool MppEncoder::there() { return MppDecoder::there() && lib().why_no_encoder.empty(); }

std::unique_ptr<MppEncoder> MppEncoder::open(const Shape &s, std::string &why) {
  if (why = !lib().why.empty() ? lib().why : lib().why_no_encoder; !why.empty())
    return nullptr;
  std::unique_ptr<MppEncoder> e(new MppEncoder);
  e->_shape = s;
  mpp::Api *api = nullptr;
  if (lib().mpp_create(&e->_ctx, &api) != mpp::kOk || !api)
    return why = "MPP gives no encoder", nullptr;
  e->_call = static_cast<MppDecoder::Calls *>(api);
  int64_t ms = kEncodeMs;
  api->control(e->_ctx, mpp::kSetInputTimeout, &ms), api->control(e->_ctx, mpp::kSetOutputTimeout, &ms);
  if (const int rc = lib().mpp_init(e->_ctx, mpp::kEncoder, mpp::kHevc); rc != mpp::kOk)
    return why = "the board's encoder does not start (" + std::to_string(rc) + ")", nullptr;
  mpp::EncCfg cfg = nullptr;
  if (lib().mpp_enc_cfg_init(&cfg) != mpp::kOk)
    return why = "MPP gives no encoder's settings", nullptr;
  const int w = s.width, h = s.height;
  for (const auto &[name, value] : std::initializer_list<std::pair<const char *, int>>{
           {"codec:type", mpp::kHevc},
           {"prep:width", w},
           {"prep:height", h},
           {"prep:hor_stride", static_cast<int>(s.stride)},
           {"prep:ver_stride", h},
           {"prep:format", s.format == kXrgb ? mpp::kBgra : mpp::kRgba},
           {"prep:colorspace", h == 576 ? mpp::kSpcBt470bg : mpp::kSpcSmpte170m}, // (BT.601, both: it makes them so, and the stream says it)
           {"prep:range", mpp::kRangeLimited},
           {"rc:mode", mpp::kRcVbr},
           {"rc:bps_target", kBitrate},
           {"rc:bps_max", kBitrate / 16 * 17},
           {"rc:bps_min", kBitrate / 16},
           {"rc:fps_in_num", s.fps},
           {"rc:fps_in_denom", 1},
           {"rc:fps_out_num", s.fps},
           {"rc:fps_out_denom", 1},
           {"rc:gop", 2 * s.fps},
           {"rc:qp_init", -1}, // (without these it takes what it likes: five times the rate)
           {"rc:qp_min", 10},
           {"rc:qp_max", 51},
           {"rc:qp_min_i", 10},
           {"rc:qp_max_i", 51},
           {"rc:qp_ip", 2},
       })
    if (const int rc = lib().mpp_enc_cfg_set_s32(cfg, name, value); rc != mpp::kOk && why.empty())
      why = std::string("MPP refuses ") + name + " (" + std::to_string(rc) + ")";
  if (const int rc = api->control(e->_ctx, mpp::kSetEncCfg, cfg); rc != mpp::kOk && why.empty())
    why = "the board's encoder does not take " + std::to_string(w) + "x" + std::to_string(h) + " (" + std::to_string(rc) + ")";
  lib().mpp_enc_cfg_deinit(cfg);
  int each = mpp::kHeaderEachIdr;
  if (const int rc = api->control(e->_ctx, mpp::kSetHeaderMode, &each); rc != mpp::kOk && why.empty())
    why = "MPP refuses the stream's parameters in each keyframe (" + std::to_string(rc) + ")";
  return why.empty() ? std::move(e) : nullptr;
}

MppEncoder::~MppEncoder() {
  if (_ctx)
    lib().mpp_destroy(_ctx);
  if (_buffer)
    lib().mpp_buffer_put_with_caller(_buffer, __func__);
  if (_buffers)
    lib().mpp_buffer_group_put(_buffers);
}

bool MppEncoder::encode(const uint8_t *rows, std::vector<uint8_t> &out, std::string &why) {
  const size_t size = static_cast<size_t>(_shape.stride) * _shape.height;
  if (!_buffer && (lib().mpp_buffer_group_get(&_buffers, mpp::kDrm, mpp::kInternal, "fpvnow", __func__) != mpp::kOk ||
                   lib().mpp_buffer_get_with_tag(_buffers, &_buffer, size, "fpvnow", __func__) != mpp::kOk))
    return why = "no buffer from MPP", false;
  void *to = lib().mpp_buffer_get_ptr_with_caller(_buffer, __func__);
  if (!to)
    return why = "no buffer from MPP", false;
  std::memcpy(to, rows, size); // (not in the processor's cache: nothing to be looked after)
  return encode(_buffer, out, why);
}

bool MppEncoder::encode(const GpuFrame &f, std::vector<uint8_t> &out, std::string &why) {
  if (f.modifier != 0 || f.offset != 0)
    return why = "the encoder does not take such a picture", false;
  mpp::BufferInfo info{};
  info.type = mpp::kExtDma, info.size = static_cast<size_t>(f.stride) * f.height, info.fd = f.fd;
  mpp::Buffer b = nullptr;
  if (lib().mpp_buffer_import_with_tag(nullptr, &info, &b, "fpvnow", __func__) != mpp::kOk || !b)
    return why = "MPP does not take the picture's buffer", false;
  const bool ok = encode(b, out, why);
  lib().mpp_buffer_put_with_caller(b, __func__);
  return ok;
}

bool MppEncoder::encode(void *buffer, std::vector<uint8_t> &out, std::string &why) {
  out.clear();
  mpp::Frame f = nullptr;
  if (lib().mpp_frame_init(&f) != mpp::kOk)
    return why = "MPP has no memory left", false;
  lib().mpp_frame_set_width(f, static_cast<uint32_t>(_shape.width)), lib().mpp_frame_set_height(f, static_cast<uint32_t>(_shape.height));
  lib().mpp_frame_set_hor_stride(f, _shape.stride), lib().mpp_frame_set_ver_stride(f, static_cast<uint32_t>(_shape.height));
  lib().mpp_frame_set_fmt(f, _shape.format == kXrgb ? mpp::kBgra : mpp::kRgba);
  lib().mpp_frame_set_buffer(f, buffer);
  int rc = _call->encode_put_frame(_ctx, f);
  lib().mpp_frame_deinit(&f);
  mpp::Packet p = nullptr;
  if (rc == mpp::kOk)
    rc = _call->encode_get_packet(_ctx, &p);
  if (rc != mpp::kOk || !p)
    return why = "the board's encoder gave nothing (" + std::to_string(rc) + ")", false;
  const auto *data = static_cast<const uint8_t *>(lib().mpp_packet_get_pos(p));
  out.assign(data, data + lib().mpp_packet_get_length(p));
  lib().mpp_packet_deinit(&p);
  if (out.empty()) // (what MPP hands out, with no error, for a picture that it or the kernel failed at)
    return why = "the board's encoder failed", false;
  return true;
}

} // namespace fpv
