// SPDX-License-Identifier: MIT
// The part of Rockchip's MPP (the Media Process Platform, github.com/rockchip-linux/mpp) that mpp.cpp calls, taken from its inc/ (commit
// 8d694c80): only what is needed, so that fpvNOW builds without its headers and loads the library where there is one. Its files are
// "Apache-2.0 OR MIT"; this excerpt is under the second:
//
// Copyright (c) 2015 Rockchip Electronics Co., Ltd.
//
// Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated documentation files (the
// "Software"), to deal in the Software without restriction, including without limitation the rights to use, copy, modify, merge, publish,
// distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the Software is furnished to do so, subject to
// the following conditions:
//
// The above copyright notice and this permission notice shall be included in all copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
// MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR
// ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE
// SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
#pragma once
#include <cstddef>
#include <cstdint>

namespace mpp {

using Ctx = void *;
using Packet = void *;
using Frame = void *;
using Buffer = void *;
using Group = void *;
using EncCfg = void *;

struct BufferInfo { // (MppBufferInfo)
  int type;
  size_t size;
  void *ptr, *hnd;
  int fd, index;
};

struct Api { // (MppApi: those not called here without their types)
  uint32_t size, version;
  void *decode;
  int (*decode_put_packet)(Ctx, Packet);
  int (*decode_get_frame)(Ctx, Frame *);
  void *encode;
  int (*encode_put_frame)(Ctx, Frame);
  int (*encode_get_packet)(Ctx, Packet *);
  void *isp, *isp_put_frame, *isp_get_frame, *poll, *dequeue, *enqueue;
  int (*reset)(Ctx);
  int (*control)(Ctx, int cmd, void *param);
  uint32_t reserv[16];
};

constexpr int kOk = 0, kBufferFull = -1012;         // MPP_RET
constexpr int kDecoder = 0, kEncoder = 1;           // MppCtxType
constexpr int kHevc = 0x01000004;                   // MppCodingType
constexpr int kExtDma = 2, kDrm = 3, kInternal = 0; // MppBufferType, MppBufferMode
constexpr int kFormatMask = 0xfffff, kYuv420sp = 0; // MppFrameFormat
constexpr int kBgra = 0x1000c, kRgba = 0x1000d;      // ... (named as they lie in memory)
constexpr int kRangeLimited = 1, kRangeFull = 2;                       // MppFrameColorRange
constexpr int kSpcUnknown = 2, kSpcBt470bg = 5, kSpcSmpte170m = 6; // MppFrameColorSpace
constexpr int kLogFatal = 1;

constexpr int kSetInputTimeout = 0x200006, kSetOutputTimeout = 0x200007; // MpiCmd: ms, an int64_t
constexpr int kSetExtBufGroup = 0x310002, kSetInfoChangeReady = 0x310003;
constexpr int kSetParserSplitMode = 0x310005, kSetDisableError = 0x31000b, kSetImmediateOut = 0x31000c; // a uint32_t

constexpr int kSetEncCfg = 0x320001, kSetHeaderMode = 0x328001; // an EncCfg; an int:
constexpr int kHeaderEachIdr = 1;
constexpr int kRcVbr = 0; // MppEncRcMode

// The library's functions, by name: X(result, name, arguments)
#define MPP_FUNCTIONS(X)                                                      \
  X(int, mpp_create, (Ctx *, Api **))                                         \
  X(int, mpp_init, (Ctx, int type, int coding))                               \
  X(int, mpp_destroy, (Ctx))                                                  \
  X(int, mpp_packet_init, (Packet *, void *data, size_t size))                \
  X(int, mpp_packet_deinit, (Packet *))                                       \
  X(void, mpp_packet_set_pts, (Packet, int64_t))                              \
  X(int, mpp_frame_deinit, (Frame *))                                         \
  X(uint32_t, mpp_frame_get_width, (Frame))                                   \
  X(uint32_t, mpp_frame_get_height, (Frame))                                  \
  X(uint32_t, mpp_frame_get_hor_stride, (Frame))                              \
  X(uint32_t, mpp_frame_get_ver_stride, (Frame))                              \
  X(int, mpp_frame_get_fmt, (Frame))                                          \
  X(int, mpp_frame_get_color_range, (Frame))                                  \
  X(int, mpp_frame_get_colorspace, (Frame))                                   \
  X(int64_t, mpp_frame_get_pts, (Frame))                                      \
  X(uint32_t, mpp_frame_get_info_change, (Frame))                             \
  X(Buffer, mpp_frame_get_buffer, (Frame))                                    \
  X(int, mpp_buffer_get_fd_with_caller, (Buffer, const char *caller))         \
  X(int, mpp_buffer_group_get, (Group *, int type, int mode, const char *tag, const char *caller)) \
  X(int, mpp_buffer_group_clear, (Group))                                     \
  X(int, mpp_buffer_group_put, (Group))
// ... and the encoder's, beside those
#define MPP_ENCODER_FUNCTIONS(X)                                              \
  X(int, mpp_enc_cfg_init, (EncCfg *))                                        \
  X(int, mpp_enc_cfg_deinit, (EncCfg))                                        \
  X(int, mpp_enc_cfg_set_s32, (EncCfg, const char *name, int32_t))            \
  X(int, mpp_frame_init, (Frame *))                                           \
  X(void, mpp_frame_set_width, (Frame, uint32_t))                             \
  X(void, mpp_frame_set_height, (Frame, uint32_t))                            \
  X(void, mpp_frame_set_hor_stride, (Frame, uint32_t))                        \
  X(void, mpp_frame_set_ver_stride, (Frame, uint32_t))                        \
  X(void, mpp_frame_set_fmt, (Frame, int))                                    \
  X(void, mpp_frame_set_buffer, (Frame, Buffer))                              \
  X(void *, mpp_packet_get_pos, (Packet))                                     \
  X(size_t, mpp_packet_get_length, (Packet))                                  \
  X(int, mpp_buffer_get_with_tag, (Group, Buffer *, size_t, const char *tag, const char *caller)) \
  X(int, mpp_buffer_import_with_tag, (Group, BufferInfo *, Buffer *, const char *tag, const char *caller)) \
  X(void *, mpp_buffer_get_ptr_with_caller, (Buffer, const char *caller))     \
  X(int, mpp_buffer_put_with_caller, (Buffer, const char *caller))

} // namespace mpp
