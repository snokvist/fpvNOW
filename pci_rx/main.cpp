// SPDX-License-Identifier: GPL-2.0-only
// pci_rx BDF PID FD: an RTL8822CE's samples (20 MS/s, both antennas) into the PciFeed that process PID (fpvNOW) has open as
// FD, until that asks for the end or is gone. As root, and never by itself: the card has no IOMMU to confine it, so only
// under pcie_direct_run.py, which takes it from the kernel driver and gives it back however this ends.
// Frequency and gain as the feed asks, live: a gain change without a gap, a frequency by a new run of the stream.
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
#include <string>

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
double centre(int ch) { return ((ch < 16 ? 2407 : 5000) + 5 * ch) * 1e6; }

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
  const auto select = [](int ch) { return SelectedChannel{.Channel = static_cast<uint8_t>(ch), .ChannelOffset = 0, .ChannelWidth = CHANNEL_WIDTH_20}; };
  const auto wanted = [&] { return channel(f->want_hz); };
  int ch = wanted();
  dev->InitWrite(select(ch));
  share_with_bluetooth(*t);

  constexpr double kBank = wsdr::Stream8822c::kBankSamples / PciFeed::kFs; // s
  wsdr::Session session(*t);
  int fails = 0;
  for (uint64_t gen = 1; fails < 20 && !ends() && !t->dma_fault(); gen++) {
    if (const int to = wanted(); to != ch)
      dev->SetMonitorChannel(select(ch = to));
    wsdr::StreamCfg c;
    c.la.rate_sel = 2, c.la.dma_type = 4, c.la.no_cca = true; // 20 MS/s, both antennas
    c.la.igi = f->want_igi & 0x7F, c.live_igi = &f->want_igi;
    c.guard_us = 5;
    wsdr::Stream8822c stream(session, c);
    double start = 1e300; // when the run's first sample came: the earliest any bank says (with 50 ppm for the clocks)
    uint64_t banks = 0;
    const auto r = stream.run(
        [&](const uint8_t *b, const wsdr::BankInfo &bi) {
          start = std::min(start + kBank * 50e-6, now_s() - bi.end_us * 1e-6 - (static_cast<double>(bi.seq) + 1) * kBank);
          if (!bi.stale) { // (else: partly the ring's old contents. The reader sees the hole)
            const uint64_t p = f->put.load(std::memory_order_relaxed);
            f->meta[p % PciFeed::kBanks] = {bi.seq, start + static_cast<double>(bi.seq) * kBank, centre(ch), gen};
            std::memcpy(f->data[p % PciFeed::kBanks], b, PciFeed::kBytes);
            f->put.store(p + 1, std::memory_order_release);
            fpv::feed_wake(*f);
          }
          return ++banks % 64 != 0 || (!ends() && wanted() == ch); // (every 26 ms)
        },
        &g_stop);
    // (one that ran for a second and then failed is not one that keeps failing)
    fails = r.error.empty() || banks > 2441 ? 0 : fails + 1;
    std::fprintf(stderr, "channel %d: %llu banks, %llu stale%s%s\n", ch, static_cast<unsigned long long>(banks), static_cast<unsigned long long>(r.stale),
                 r.error.empty() ? "" : ", ", r.error.c_str());
  }
  dev->Stop();
  return fails < 20 && !t->dma_fault() ? 0 : 1;
}
