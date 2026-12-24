// SPDX-License-Identifier: GPL-2.0-only
// The samples of a PCIe card (the Steam Deck's RTL8822CE) from pci_rx, which has the card, as root, and does nothing else;
// fpvNOW stays an ordinary user's program. Shared memory fpvNOW makes (a memfd: no file, gone with the two): one
// writer of the banks (pci_rx), one of the wishes (fpvNOW).
#pragma once
#include <atomic>
#include <cstdint>

namespace fpv {

struct PciFeed {
  static constexpr uint32_t kBanks = 512, kBytes = 65536; // 210 ms at 20 MS/s
  static constexpr double kFs = 20e6;
  struct Meta {
    uint64_t seq;     // within gen
    double t_utc;     // of its first sample
    double centre_hz; // the hardware's
    uint64_t gen;     // the run of the stream (a new one for each frequency)
  };
  // fpvNOW's
  std::atomic<double> want_hz; // the hardware centre (the 5 MHz step nearest to it)
  std::atomic<int> want_igi;   // the gain, as the chip's register has it (wsdr::Receiver::igi_for)
  std::atomic<uint32_t> stop;  // pci_rx is to end
  // pci_rx's
  alignas(64) std::atomic<uint64_t> put; // banks so far; bank n is at n % kBanks
  alignas(64) Meta meta[kBanks];
  alignas(4096) uint8_t data[kBanks][kBytes]; // both antennas in a word, as the 8812BU's (LA dma_type 4)
};
static_assert(std::atomic<double>::is_always_lock_free && std::atomic<uint64_t>::is_always_lock_free);

} // namespace fpv
