// SPDX-License-Identifier: GPL-2.0-only
// pci_steps BDF OUT SECONDS WAY[,WAY..] STEP,STEP,.. [EVERY_MS] [IGI]: for measurements. The RTL8822CE's stream at 2.4 GHz goes on while its
// synthesizer is moved from one step (2407 + 5 * step MHz) to the next, and the banks around each move go to OUT. As root, only
// under pcie_direct_run.py (main.cpp). Receives only.
//   ways: 0 the register on both paths, 1 with the RF bus held meanwhile, 2 and the front end told, 3 and the baseband reset (as devourer's fast retune)
// OUT: per move a line in OUT.txt: number way from to t_before t_after rf18_a rf18_b; per bank in OUT.bin: 64 KiB; in OUT.idx: move seq t_start
#include <libusb.h>
#include <sched.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "../src/pci_feed.h"
#include "PcieTransport.h"
#include "WiFiDriver.h"
#include "bulkin88xx.h"
#include "logger.h"
#include "session.h"
#include "stream_cu.h"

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
double now_s() {
  timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return static_cast<double>(t.tv_sec) + static_cast<double>(t.tv_nsec) * 1e-9;
}
void until(double at) {
  const timespec t{static_cast<time_t>(at), static_cast<long>((at - static_cast<double>(static_cast<time_t>(at))) * 1e9)};
  clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &t, nullptr);
}
std::vector<int> list(const char *s) {
  std::vector<int> v;
  std::istringstream in(s);
  for (std::string w; std::getline(in, w, ',');)
    v.push_back(std::atoi(w.c_str()));
  return v;
}
struct Move {
  int way, from, to;
  double t0, t1;
  uint32_t a, b;
};
} // namespace

int main(int argc, char **argv) {
  if (argc < 6 || !std::getenv("DEVOURER_PCIE_DIRECT"))
    return std::fprintf(stderr, "usage: pcie_direct_run.py run BDF -- pci_steps BDF OUT SECONDS WAYS STEPS [EVERY_MS] [IGI]\n"), 2;
  const std::string out = argv[2];
  const double seconds = std::atof(argv[3]), every = argc > 6 ? std::atof(argv[6]) * 1e-3 : 20e-3;
  const std::vector<int> ways = list(argv[4]), steps = list(argv[5]);
  const int igi = argc > 7 ? std::atoi(argv[7]) : 0x40;
  for (int sig : {SIGTERM, SIGINT, SIGHUP})
    std::signal(sig, [](int) { g_stop = true; });
  const sched_param rt{40};
  sched_setscheduler(0, SCHED_FIFO, &rt);
  fpv::bind_to_core(true);

  auto log = std::make_shared<Logger>();
  log->set_level(Logger::Level::Warn);
  devourer::PcieTransport::Config pc;
  pc.direct = true, pc.rx_ring_len = wsdr::InOrderReader::kRing, pc.rx_buf_size = wsdr::InOrderReader::kBuffer;
  const auto t = devourer::PcieTransport::Open(argv[1], log, pc);
  devourer::DeviceConfig dc;
  dc.tuning.thermal_track = false, dc.tuning.j3_runtime_thread = false;
  WiFiDriver driver(log);
  const auto dev = t ? driver.CreateRadioPcie(t, dc) : nullptr;
  if (!dev)
    return std::fprintf(stderr, "the card did not open\n"), 1;
  const auto select = [](int ch) { return SelectedChannel{.Channel = static_cast<uint8_t>(ch), .ChannelOffset = 0, .ChannelWidth = CHANNEL_WIDTH_20}; };
  dev->InitWrite(select(161));
  dev->SetMonitorChannel(select(6));

  constexpr uint16_t kA = 0x3c00 + (0x18 << 2), kB = 0x4c00 + (0x18 << 2);
  const auto r32 = [&](uint16_t a) { return t->mmio_read<uint32_t>(a); };
  const auto w32 = [&](uint16_t a, uint32_t v) { t->mmio_write<uint32_t>(a, v); };
  const uint32_t a0 = r32(kA), b0 = r32(kB);
  std::fprintf(stderr, "RF 0x18: %08x %08x; 1c90 %08x 1830 %08x 4130 %08x 0 %08x\n", a0, b0, r32(0x1c90), r32(0x1830), r32(0x4130), r32(0));

  constexpr double kBank = 8192 / 20e6;
  std::vector<Move> moves;
  moves.reserve(100000);
  std::atomic<double> last{-1e9};
  std::atomic<int> count{0};
  std::atomic<bool> end{false}, live{false};
  std::thread hopper([&] {
    int at = 6;
    while (!live && !end)
      usleep(1000);
    double next = now_s() + 0.05;
    for (size_t k = 0; !end; k++) {
      next += every;
      until(next + static_cast<double>(k * 37 % 409) * 1e-6); // (all over the banks)
      const int way = ways[k / steps.size() % ways.size()], to = steps[k % steps.size()];
      const uint32_t c90 = r32(0x1c90), a830 = r32(0x1830), b130 = r32(0x4130), c0 = r32(0);
      const uint32_t a = (a0 & ~0xFFu) | static_cast<uint32_t>(to), b = (b0 & ~0xFFu) | static_cast<uint32_t>(to);
      Move m{way, at, to, now_s(), 0, 0, 0};
      if (way >= 1)
        w32(0x1c90, c90 & ~(1u << 8));
      w32(kA, a), w32(kB, b);
      if (way >= 1)
        w32(0x1c90, c90 | 1u << 8);
      if (way >= 2)
        w32(0x1830, a830 | 1u << 29), w32(0x4130, b130 | 1u << 29);
      if (way >= 3)
        w32(0, c0 | 1u << 16), w32(0, c0 & ~(1u << 16)), w32(0, c0 | 1u << 16);
      m.a = r32(kA);
      m.t1 = now_s(), m.b = r32(kB);
      moves.push_back(m);
      last = m.t0, count++, at = to;
    }
  });

  FILE *idx = std::fopen((out + ".idx").c_str(), "w");
  std::vector<uint8_t> mem(static_cast<size_t>(700) << 20);
  size_t used = 0;
  wsdr::Session session(*t);
  wsdr::StreamCfg c;
  c.la.rate_sel = 2, c.la.dma_type = 4, c.la.no_cca = true, c.la.igi = igi, c.guard_us = 5;
  wsdr::Stream8822c stream(session, c);
  double start = 1e300, begun = 0, gap = 0, before = 0;
  uint64_t stale = 0;
  const auto r = stream.run(
      [&](const uint8_t *b, const wsdr::BankInfo &bi) {
        const double now = now_s();
        if (begun == 0)
          begun = now, live = true;
        else
          gap = std::max(gap, now - before);
        before = now;
        start = std::min(start + kBank * 50e-6, now - bi.end_us * 1e-6 - (static_cast<double>(bi.seq) + 1) * kBank);
        const double t0 = start + static_cast<double>(bi.seq) * kBank, l = last;
        stale += bi.stale;
        if (t0 + kBank > l - 100e-6 && t0 < l + 3.5e-3 && used + 65536 <= mem.size()) {
          std::memcpy(&mem[used], b, 65536), used += 65536;
          std::fprintf(idx, "%d %u %.7f %d\n", count.load() - 1, bi.seq, t0, bi.stale);
        }
        return !g_stop && now - begun < seconds && !t->dma_fault();
      },
      &g_stop);
  end = true;
  hopper.join();
  std::fclose(idx);
  std::fprintf(stderr, "%llu banks, %llu stale, longest between two %.0f us, end_max %.1f us, %zu moves; %s\n", static_cast<unsigned long long>(r.banks), static_cast<unsigned long long>(stale), gap * 1e6, r.end_max_us, moves.size(),
               r.error.empty() ? "no error" : r.error.c_str());
  dev->Stop();
  if (FILE *f = std::fopen((out + ".bin").c_str(), "wb"))
    std::fwrite(mem.data(), 1, used, f), std::fclose(f);
  if (FILE *f = std::fopen((out + ".txt").c_str(), "w")) {
    for (size_t k = 0; k < moves.size(); k++)
      std::fprintf(f, "%zu %d %d %d %.7f %.7f %08x %08x\n", k, moves[k].way, moves[k].from, moves[k].to, moves[k].t0, moves[k].t1, moves[k].a, moves[k].b);
    std::fclose(f);
  }
  return r.error.empty() ? 0 : 1;
}
