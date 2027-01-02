// SPDX-License-Identifier: GPL-2.0-only
// A layer of the display's own under the window (a screen with no desktop: window_kms.cpp). The decoder's drawing thread writes the picture's rows
// straight into it, and the display scales it: no copy in between, and nothing for the graphics chip, which then draws the window only when that changes.
#pragma once
#include <cstdint>
#include <memory>

namespace fpv {

struct GpuFrame;

class PictureLayer {
public:
  virtual ~PictureLayer() = default;
  // The decoder's thread: where the next picture's rows go, width x 4 bytes each, one after the other (R G B X); null: not of this size
  virtual uint8_t *back(int width, int height) = 0;
  // ... and all of them are there. The window's thread puts it up (Host::layer_show)
  virtual void done(uint64_t seq, double t_first, double t_last, double t_decoded) = 0;
  // ... and the same picture to be recorded, in the buffer it is in, which is not drawn into again while this is held. Null: enough are held
  // already, and the screen comes first
  virtual std::shared_ptr<GpuFrame> lend() { return nullptr; }
};

} // namespace fpv
