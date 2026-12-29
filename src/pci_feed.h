// SPDX-License-Identifier: GPL-2.0-only
// The samples of a PCIe card (the Steam Deck's RTL8822CE) from pci_rx, which has the card, as root, and does nothing else;
// fpvNOW stays an ordinary user's program. Shared memory fpvNOW makes (a memfd: no file, gone with the two): one
// writer of the banks (pci_rx), one of the wishes (fpvNOW).
#pragma once
#include <linux/futex.h>
#include <sched.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <string>

namespace fpv {

struct PciFeed {
  static constexpr uint32_t kBanks = 512, kBytes = 65536; // 210 ms at 20 MS/s
  static constexpr double kFs = 20e6;
  // A run at 2442 MHz has the whole 2.4 GHz band folded into 5 MS/s (an 80 MHz channel, nothing filtered: ExpressLRS, elrs_slots.h)
  static constexpr double kFoldHz = 2442e6, kFoldFs = 5e6;
  static double fs(double began_hz) { return began_hz == kFoldHz ? kFoldFs : kFs; } // (of a run, by where its first bank was)
  struct Meta {
    uint64_t seq;     // within gen
    double t_utc;     // of its first sample
    double centre_hz; // the hardware's
    uint64_t gen;     // the run of the stream (a new one for each frequency)
  };
  // Moves of the synthesizer while the run goes on (at 2.4 GHz: with an ExpressLRS link)
  static constexpr uint32_t kMoves = 64;
  struct Move {
    double t_utc;
    double hz;    // one of the 5 MHz steps from 2412 to 2472 MHz
    uint64_t gen; // the run it is for (another one's: left out)
  };
  // fpvNOW's
  std::atomic<double> want_hz; // the hardware centre (the 5 MHz step nearest to it)
  std::atomic<int> want_igi;   // the gain, as the chip's register has it (wsdr::Receiver::igi_for)
  std::atomic<uint32_t> stop;  // pci_rx is to end
  // pci_rx's
  alignas(64) std::atomic<uint64_t> put; // banks so far; bank n is at n % kBanks
  alignas(64) Meta meta[kBanks];
  // (between the two, where there was nothing: the places of the rest are the simulator's too)
  alignas(64) std::atomic<uint64_t> asked; // fpvNOW's: moves asked for so far, in the order of their time; n is at n % kMoves
  Move ask[kMoves];
  alignas(64) std::atomic<uint64_t> moved; // pci_rx's: those made, with the time each really began. In before the bank it is in
  Move done[kMoves];
  alignas(4096) uint8_t data[kBanks][kBytes]; // both antennas in a word, as the 8812BU's (LA dma_type 4)
};
static_assert(offsetof(PciFeed, meta) == 128 && offsetof(PciFeed, data) == 20480 && sizeof(PciFeed) == 20480 + size_t{PciFeed::kBanks} * PciFeed::kBytes);
static_assert(std::atomic<double>::is_always_lock_free && std::atomic<uint64_t>::is_always_lock_free);

// A bank is in (pci_rx, after each change of put), and until one is (fpvNOW, which has seen put at `at`): the kernel wakes
// the reader, a futex on put's low half, between two processes (std::atomic's own wait() is for one). The wait ends by itself
// after a moment, for the end of the program and for a pci_rx that wakes nobody. MEASURED against looking every 100 us:
// docs/measurements.md
static_assert(std::endian::native == std::endian::little);
inline void feed_wake(PciFeed &f) { syscall(SYS_futex, reinterpret_cast<uint32_t *>(&f.put), FUTEX_WAKE, 1, nullptr, nullptr, 0); }
inline void feed_wait(PciFeed &f, uint64_t at, long timeout_us = 1000) {
  const timespec t{timeout_us / 1000000, timeout_us % 1000000 * 1000};
  syscall(SYS_futex, reinterpret_cast<uint32_t *>(&f.put), FUTEX_WAIT, static_cast<uint32_t>(at), &t, nullptr, 0);
}

// The processor's last core, both its threads, is pci_rx's while it runs; the card's two decoder threads have the one before
// it together. pci_rx has real-time priority and wakes every 20 us or so, and put anywhere, the decoder threads fell behind
// real time for 10 to 30 ms at a time. MEASURED on a Steam Deck, a weak signal: 8.2 and 8.4 % of strips over 5 ms late,
// 0.0 % so. Together rather than on a core each: that core's clock goes up (a replay, the busier thread: 50 to 53 % of real
// time at 3 GHz, 62 % at 2.4). (Cores of one thread each: anywhere but on pci_rx's. Too few cores: nobody is bound)
inline void bind_to_core(bool pci_rx) {
  const int n = static_cast<int>(sysconf(_SC_NPROCESSORS_ONLN));
  const auto core = [](int cpu) {
    std::string s;
    std::getline(std::ifstream("/sys/devices/system/cpu/cpu" + std::to_string(cpu) + "/topology/thread_siblings_list"), s);
    return s;
  };
  cpu_set_t last, before, others;
  CPU_ZERO(&last);
  CPU_ZERO(&before);
  CPU_ZERO(&others);
  std::string b; // (the core before the last)
  for (int c = n - 1; c >= 0; c--) {
    const std::string s = core(c);
    if (s.empty())
      return;
    if (s == core(n - 1)) {
      CPU_SET(c, &last);
      continue;
    }
    CPU_SET(c, &others);
    if (b.empty())
      b = s;
    if (s == b)
      CPU_SET(c, &before);
  }
  if (CPU_COUNT(&others) >= 4)
    sched_setaffinity(0, sizeof last, pci_rx ? &last : CPU_COUNT(&before) > 1 ? &before : &others);
}

} // namespace fpv
