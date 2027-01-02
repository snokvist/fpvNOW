// SPDX-License-Identifier: GPL-2.0-only
// H.265 by the video decoder of a Rockchip board (RK3566), through the maker's library, MPP: loaded where there is one, so the program
// starts without it. Its pictures are NV12 in the decoder's own buffers, for a layer of the display (Host::layer_put).
// And its encoder, for what is recorded there.
#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "gpu_frame.h"

namespace fpv {

class MppDecoder {
public:
  using Sink = std::function<void(std::shared_ptr<GpuFrame> f, uint64_t n)>; // on the decoder's own thread; n: the frame's number, as put in
  static bool there(); // this computer has such a decoder, and the library
  static std::shared_ptr<MppDecoder> open(Sink sink, std::string &why); // null: why
  ~MppDecoder(); // no picture after it; those given out stay good
  // A whole frame (Annex B). One it has no room for is left out: the picture heals. False: it takes none any more
  bool put(const uint8_t *data, size_t size, uint64_t n, std::string &why);

private:
  MppDecoder() = default;
  void run();
  void picture(void *frame);

  Sink _sink;
  void *_ctx = nullptr, *_buffers = nullptr;
  friend class MppEncoder;
  struct Calls;
  Calls *_call = nullptr; // the decoder's own functions (mpp::Api)
  bool _told = false;     // of pictures that are not NV12
  std::atomic<bool> _stop{false};
  std::thread _thread;
};

// Pictures in R G B X or B G R X to H.265: each at once, a keyframe with the stream's parameters every 2 s. For one thread
class MppEncoder {
public:
  static bool there();
  struct Shape {
    int width = 0, height = 0;
    uint32_t stride = 0, format = 0; // (gpu_frame.h: kXbgr, kXrgb)
    int fps = 50;
    bool operator==(const Shape &) const = default;
  };
  static std::unique_ptr<MppEncoder> open(const Shape &s, std::string &why); // null: why
  ~MppEncoder();
  const Shape &shape() const { return _shape; }
  // The picture (stride x height bytes, copied; or in a buffer of somebody's, as it is) as a whole frame, Annex B, into out. False: why
  bool encode(const uint8_t *rows, std::vector<uint8_t> &out, std::string &why);
  bool encode(const GpuFrame &f, std::vector<uint8_t> &out, std::string &why);

private:
  MppEncoder() = default;
  bool encode(void *buffer, std::vector<uint8_t> &out, std::string &why);
  Shape _shape;
  void *_ctx = nullptr, *_buffers = nullptr, *_buffer = nullptr; // (_buffer: for the copies)
  MppDecoder::Calls *_call = nullptr;
};

} // namespace fpv
