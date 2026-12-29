// SPDX-License-Identifier: GPL-2.0-only
// pci_rx BDF PID FD: an RTL8822CE's samples (20 MS/s, or 5 with the ExpressLRS band folded in: PciFeed::kFoldHz; both antennas) into the PciFeed that process PID (fpvNOW) has open as
// FD, until that asks for the end or is gone. As root, and never by itself: the card has no IOMMU to confine it, so only
// under pcie_direct_run.py, which takes it from the kernel driver and gives it back however this ends.
// Frequency and gain as the feed asks, live: a gain change without a gap, a frequency by a new run of the stream; but at
// 2.4 GHz from one to the next in the middle of a run, at the time asked for (PciFeed::ask).
// Exit: 0 asked to end, 1 it did not start, keeps failing, or the card reached for memory it should not, 2 usage.
#include <fcntl.h>
#include <libusb.h>
#include <poll.h>
#include <sched.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>

#include "../src/pci_feed.h"
#include "PcieTransport.h"
#include "WiFiDriver.h"
#include "bulkin88xx.h"
#include "logger.h"
#include "session.h"
#include "stream_cu.h"

using fpv::PciFeed;

// rtlreg.cpp's libusb_control_transfer (renamed there: CMakeLists.txt): the same registers, over the bus
extern "C" int LIBUSB_CALL wsdr_pcie_transfer(libusb_device_handle *h, uint8_t type, uint8_t, uint16_t at, uint16_t, unsigned char *p, uint16_t n, unsigned) {
  auto &t = *reinterpret_cast<devourer::PcieTransport *>(h);
  const auto one = [&]<class T>(T v) {
    if (type & 0x80)
      v = t.mmio_read<T>(at), std::memcpy(p, &v, sizeof v);
    else
      std::memcpy(&v, p, sizeof v), t.mmio_write<T>(at, v);
    return static_cast<int>(sizeof v);
  };
  if (at % n == 0 && n == 4)
    return one(uint32_t{});
  if (at % n == 0 && n == 2)
    return one(uint16_t{});
  for (int k = 0; k < n; k++, at++, p++)
    one(uint8_t{});
  return n;
}

namespace {

std::atomic<bool> g_stop{false};

double now_s() { return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count(); }

// The feed: fpvNOW's own memory
PciFeed *open_feed(const std::string &pid, const std::string &fd) {
  const int f = open(("/proc/" + pid + "/fd/" + fd).c_str(), O_RDWR | O_CLOEXEC);
  struct stat st{};
  if (f < 0 || fstat(f, &st) != 0 || st.st_size != static_cast<off_t>(sizeof(PciFeed)))
    return nullptr;
  void *m = mmap(nullptr, sizeof(PciFeed), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_POPULATE, f, 0);
  close(f);
  return m == MAP_FAILED ? nullptr : static_cast<PciFeed *>(m);
}

// Wi-Fi channel numbers, both bands: 1 to 13 at 2.4 GHz (ExpressLRS), 16 to 233 at 5 GHz (video)
int channel(double hz) {
  const auto step = [hz](double from, int lo, int hi) { return std::clamp(static_cast<int>(std::lround((hz / 1e6 - from) / 5)), lo, hi); };
  return hz < 3e9 ? step(2407, 1, 13) : step(5000, 16, 233);
}
constexpr int kFold = 0; // (as a channel: PciFeed::kFoldHz)
double centre(int ch) {
  if (ch == kFold)
    return PciFeed::kFoldHz;
  return ((ch < 16 ? 2407 : 5000) + 5 * ch) * 1e6;
}

// The synthesizer from one 5 MHz step at 2.4 GHz to another while the samples go on: one register for each antenna, its low
// byte the step. Nothing else has to follow at the same width. MEASURED on a Steam Deck with a carrier (steps.cpp):
// steady within 30 us, 448 moves, no bank lost; with devourer's fast retune, which also resets the baseband, a sixth of the banks
// after it were stale.
class Mover {
public:
  Mover(devourer::PcieTransport &t, PciFeed &f) : _t(t), _f(f), _th([this] { run(); }) {}
  ~Mover() { _over = true, _th.join(); }
  // From here on (a run begins, its step set by the driver), until halt()
  void begin(uint64_t gen) {
    std::lock_guard<std::mutex> l(_m);
    _a = _t.mmio_read<uint32_t>(kA), _b = _t.mmio_read<uint32_t>(kB), _gen = gen, _away = false;
  }
  // The run is over: back to where it began
  void halt() {
    std::lock_guard<std::mutex> l(_m);
    if (_away)
      _t.mmio_write<uint32_t>(kA, _a), _t.mmio_write<uint32_t>(kB, _b);
    _gen = 0, _away = false;
  }

private:
  static constexpr uint16_t kA = 0x3C00 + 0x18 * 4, kB = 0x4C00 + 0x18 * 4;
  devourer::PcieTransport &_t;
  PciFeed &_f;
  std::mutex _m;
  uint64_t _gen = 0;
  uint32_t _a = 0, _b = 0;
  bool _away = false;
  std::atomic<bool> _over{false};
  std::thread _th; // (last: the rest is there when it begins)

  void run() {
    const sched_param rt{41}; // (before the one that empties the card's ring: a move takes 4 us)
    sched_setscheduler(0, SCHED_FIFO, &rt);
    for (uint64_t n = _f.asked.load(std::memory_order_acquire); !_over;) {
      const double now = now_s();
      if (n == _f.asked.load(std::memory_order_acquire)) {
        usleep(1000);
        continue;
      }
      const PciFeed::Move o = _f.ask[n % PciFeed::kMoves];
      if (const double wait = o.t_utc - now; wait > 0) {
        const double to = std::min(o.t_utc, now + 2e-3);
        const timespec at{static_cast<time_t>(to), static_cast<long>((to - std::floor(to)) * 1e9)};
        clock_nanosleep(CLOCK_REALTIME, TIMER_ABSTIME, &at, nullptr);
        if (to < o.t_utc)
          continue; // (the run may be over meanwhile)
      }
      n++;
      const long step = std::lround((o.hz / 1e6 - 2407) / 5);
      std::lock_guard<std::mutex> l(_m);
      if (o.gen != _gen || step < 1 || step > 13 || (_a & 0xFF) > 13) // (at 5 GHz: none)
        continue;
      const uint64_t k = _f.moved.load(std::memory_order_relaxed);
      _f.done[k % PciFeed::kMoves] = {now_s(), o.hz, o.gen};
      _t.mmio_write<uint32_t>(kA, (_a & ~0xFFu) | static_cast<uint32_t>(step));
      _t.mmio_write<uint32_t>(kB, (_b & ~0xFFu) | static_cast<uint32_t>(step));
      _f.moved.store(k + 1, std::memory_order_release), _away = true;
    }
  }
};

// Bluetooth shares the 2.4 GHz side of the chip: the driver's own setting for Wi-Fi on 5 GHz (its coex_run_5g), without
// which a controller loses its link about 2 s into the stream
void share_with_bluetooth(devourer::PcieTransport &t) {
  const auto ready = [&] {
    for (int i = 0; i < 10 && !(t.mmio_read<uint8_t>(0x1703) & 0x20); i++)
      usleep(10000);
  };
  ready();
  t.mmio_write<uint32_t>(0x1700, 0x800F0038u);
  const uint32_t was = t.mmio_read<uint32_t>(0x1708);
  ready();
  t.mmio_write<uint32_t>(0x1704, (was & ~0xFF00u) | 0x3300u);
  t.mmio_write<uint32_t>(0x1700, 0xC00F0038u);
  t.mmio_write<uint8_t>(0x73, static_cast<uint8_t>(t.mmio_read<uint8_t>(0x73) | 4));
  t.mmio_write<uint32_t>(0x6C0, 0xFFFFFFFFu);
  t.mmio_write<uint32_t>(0x6C4, 0xFFFFFFFFu);
  t.mmio_write<uint32_t>(0x6C8, 0xF0FFFFFFu);
  t.mmio_write<uint16_t>(0xAA, 0x8003);
}

} // namespace

int main(int argc, char **argv) {
  if (argc != 4 || !std::getenv("DEVOURER_PCIE_DIRECT")) {
    std::fprintf(stderr, "usage: pcie_direct_run.py run BDF -- pci_rx BDF PID FD\n");
    return 2;
  }
  for (int sig : {SIGTERM, SIGINT, SIGHUP})
    std::signal(sig, [](int) { g_stop = true; });
  const int owner = static_cast<int>(syscall(SYS_pidfd_open, std::atoi(argv[2]), 0));
  PciFeed *f = owner >= 0 ? open_feed(argv[2], argv[3]) : nullptr;
  if (!f) {
    std::fprintf(stderr, "no feed: fpvNOW is gone\n");
    return 1;
  }
  const auto ends = [&] {
    pollfd p{owner, POLLIN, 0}; // (readable once the process is gone)
    return g_stop || f->stop.load(std::memory_order_relaxed) || poll(&p, 1, 0) > 0;
  };
  const sched_param rt{40};
  if (sched_setscheduler(0, SCHED_FIFO, &rt) != 0)
    std::fprintf(stderr, "no real-time priority: samples may be lost on a busy machine\n");
  fpv::bind_to_core(true); // (and the threads the driver starts with it)

  if (ends())
    return 0;
  auto log = std::make_shared<Logger>();
  log->set_level(Logger::Level::Warn);
  devourer::PcieTransport::Config pc;
  pc.direct = true, pc.rx_ring_len = wsdr::InOrderReader::kRing, pc.rx_buf_size = wsdr::InOrderReader::kBuffer;
  const auto t = devourer::PcieTransport::Open(argv[1], log, pc);
  devourer::DeviceConfig dc;
  dc.tuning.thermal_track = false, dc.tuning.j3_runtime_thread = false; // (they write registers beside the stream)
  WiFiDriver driver(log);
  const auto dev = t ? driver.CreateRadioPcie(t, dc) : nullptr;
  if (!dev) {
    std::fprintf(stderr, "the card did not open\n");
    return 1;
  }
  const auto select = [](int ch) {
    if (ch == kFold) // (80 MHz wide with channel 1 as its lowest quarter: 2442 MHz in the middle)
      return SelectedChannel{.Channel = 1, .ChannelOffset = 1, .ChannelWidth = CHANNEL_WIDTH_80};
    return SelectedChannel{.Channel = static_cast<uint8_t>(ch), .ChannelOffset = 0, .ChannelWidth = CHANNEL_WIDTH_20};
  };
  const auto wanted = [&] { const double hz = f->want_hz; return hz == PciFeed::kFoldHz ? kFold : channel(hz); };
  int ch = wanted() == kFold ? 161 : wanted(); // (the bring-up at 20 MHz, at 5 GHz: it is calibrated there)
  dev->InitWrite(select(ch));
  share_with_bluetooth(*t);
  // What devourer's change to 80 MHz sets in the receive filters and its change back to 20 leaves as it is (MEASURED on an RTL8812CU, the same chip family)
  struct Field {
    uint16_t reg;
    uint32_t mask, value;
  } narrow[] = {{0x810, 0xF000F, 0}, {0x88C, 0x30000, 0}};
  for (Field &x : narrow)
    x.value = t->mmio_read<uint32_t>(x.reg) & x.mask;

  wsdr::Session session(*t);
  Mover mover(*t, *f);
  int fails = 0;
  for (uint64_t gen = 1; fails < 20 && !ends() && !t->dma_fault(); gen++) {
    if (const int to = wanted(); to != ch) {
      dev->SetMonitorChannel(select(ch = to));
      for (const Field &x : narrow)
        if (ch != kFold)
          t->mmio_write<uint32_t>(x.reg, (t->mmio_read<uint32_t>(x.reg) & ~x.mask) | x.value);
    }
    const double kBank = wsdr::Stream8822c::kBankSamples / PciFeed::fs(centre(ch)); // s
    wsdr::StreamCfg c;
    c.la.rate_sel = ch == kFold ? 4 : 2, c.la.dma_type = 4, c.la.no_cca = true; // 20 or 5 MS/s, both antennas
    c.la.igi = f->want_igi & 0x7F, c.live_igi = &f->want_igi;
    c.guard_us = 5;
    wsdr::Stream8822c stream(session, c);
    mover.begin(gen);
    double at_hz = centre(ch); // where the bank began
    uint64_t moved = f->moved.load(std::memory_order_acquire);
    double start = 1e300; // when the run's first sample came: the earliest any bank says (with 50 ppm for the clocks)
    uint64_t banks = 0;
    const auto r = stream.run(
        [&](const uint8_t *b, const wsdr::BankInfo &bi) {
          start = std::min(start + kBank * 50e-6, now_s() - bi.end_us * 1e-6 - (static_cast<double>(bi.seq) + 1) * kBank);
          const double from = start + static_cast<double>(bi.seq) * kBank;
          for (; moved != f->moved.load(std::memory_order_acquire) && f->done[moved % PciFeed::kMoves].t_utc < from; moved++)
            at_hz = f->done[moved % PciFeed::kMoves].hz;
          if (!bi.stale) { // (else: partly the ring's old contents. The reader sees the hole)
            const uint64_t p = f->put.load(std::memory_order_relaxed);
            f->meta[p % PciFeed::kBanks] = {bi.seq, from, at_hz, gen};
            std::memcpy(f->data[p % PciFeed::kBanks], b, PciFeed::kBytes);
            f->put.store(p + 1, std::memory_order_release);
            fpv::feed_wake(*f);
          }
          return ++banks % (ch == kFold ? 16 : 64) != 0 || (!ends() && wanted() == ch); // (every 26 ms)
        },
        &g_stop);
    mover.halt();
    // (one that ran for a second and then failed is not one that keeps failing)
    fails = r.error.empty() || static_cast<double>(banks) * kBank > 1 ? 0 : fails + 1;
    std::fprintf(stderr, "channel %d: %llu banks, %llu stale%s%s\n", ch, static_cast<unsigned long long>(banks), static_cast<unsigned long long>(r.stale),
                 r.error.empty() ? "" : ", ", r.error.c_str());
  }
  dev->Stop();
  return fails < 20 && !t->dma_fault() ? 0 : 1;
}
