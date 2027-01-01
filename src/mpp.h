// SPDX-License-Identifier: GPL-2.0-only
// H.265 by the video decoder of a Rockchip board (RK3566), through the maker's library, MPP: loaded where there is one, so the program
// starts without it. Its pictures are NV12 in the decoder's own buffers, for a layer of the display (Host::layer_put).
#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <thread>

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
  struct Calls;
  Calls *_call = nullptr; // the decoder's own functions (mpp::Api)
  bool _told = false;     // of pictures that are not NV12
  std::atomic<bool> _stop{false};
  std::thread _thread;
};

} // namespace fpv
