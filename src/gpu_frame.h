// SPDX-License-Identifier: GPL-2.0-only
// A finished picture in the graphics chip's or the video decoder's own memory (a dmabuf), shown as it is, without a copy: as the window's
// texture, or in a layer of the display's own (window_impl.h: Host::layer_put). Whoever makes one says here what it holds.
#pragma once
#include <cstdint>
#include <memory>

namespace fpv {

constexpr uint32_t fourcc(char a, char b, char c, char d) { // (Linux's names of the formats: drm_fourcc.h)
  return static_cast<uint32_t>(a) | static_cast<uint32_t>(b) << 8 | static_cast<uint32_t>(c) << 16 | static_cast<uint32_t>(d) << 24;
}
constexpr uint32_t kXrgb = fourcc('X', 'R', '2', '4'); // B, G, R, X in memory
constexpr uint32_t kXbgr = fourcc('X', 'B', '2', '4'); // R, G, B, X
constexpr uint32_t kNv12 = fourcc('N', 'V', '1', '2'); // the brightness, then the colours at half the size

struct GpuFrame {
  int fd = -1; // (the buffer's: not closed here)
  int width = 0, height = 0;
  uint32_t stride = 0, offset = 0;
  uint64_t modifier = 0;
  uint32_t format = kXrgb;
  uint32_t uv_stride = 0, uv_offset = 0;  // NV12: the colours, in the same buffer
  bool bt601 = false, full_range = false; // NV12: what they mean (else BT.709; 16 to 235)
  bool square = true;                     // its pixels are, so its shape is its size; else the picture is 4:3 or 16:9, as the settings have it
  bool reused = false;                    // its maker draws into it again some pictures later, held or not
  std::shared_ptr<void> hold;             // the maker's buffer, its own again once this is gone
};

} // namespace fpv
