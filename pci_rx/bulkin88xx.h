// SPDX-License-Identifier: GPL-2.0-only
// waybeam-sdr's InOrderReader, for a PCIe card: the received packets in order, from the card's DMA ring.
#pragma once
#include <libusb.h>

#include <chrono>
#include <thread>
#include <vector>

#include "PcieDma88xx.h"
#include "PcieTransport.h"

namespace wsdr {
inline void orphan_transfer(libusb_transfer *, std::vector<uint8_t> &&) {} // (USB's, named in c2h88xx.cpp; not called here)

class InOrderReader {
public:
  static constexpr uint32_t kRing = 96, kBuffer = 16256; // (all that the card's one page of memory holds)
  InOrderReader(devourer::PcieTransport *t, void *, int, size_t = 0) : _t(t), _d(static_cast<devourer::PcieDma88xx *>(&t->dma_plane())) {}
  struct Done {
    const uint8_t *data;
    int len;
    int status;
  };
  void start() {}
  void stop() {}
  size_t depth() const { return kRing; }
  bool next(Done &o, unsigned ms) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    for (;;) {
      if (const uint8_t *b = _d->rx_peek()) {
        // (its length, as its descriptor has it: the payload, the driver info in 8 bytes, the shift)
        const int used = 24 + ((b[0] | b[1] << 8) & 0x3FFF) + (b[2] & 0xF) * 8 + (b[3] & 3);
        o = {b, used <= static_cast<int>(kBuffer) ? used : -1, LIBUSB_TRANSFER_COMPLETED};
        return true;
      }
      if (std::chrono::steady_clock::now() > end)
        return false;
      std::this_thread::sleep_for(std::chrono::microseconds(20));
    }
  }
  void release() { _d->rx_release(); }
  // Packets that wait here: the card's index (the high half of its register) against ours
  size_t ready() const {
    const uint32_t i = _t->mmio_read<uint32_t>(0x3B4), hw = i >> 16 & 0xFFF, sw = i & 0xFFF;
    return hw < kRing && sw < kRing ? (hw + kRing - sw) % kRing : 0;
  }
  void drain(unsigned ms) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    for (Done d; std::chrono::steady_clock::now() < end;)
      if (next(d, 1))
        release();
  }

private:
  devourer::PcieTransport *_t;
  devourer::PcieDma88xx *_d;
};
} // namespace wsdr
