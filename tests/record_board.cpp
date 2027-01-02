// SPDX-License-Identifier: GPL-2.0-only
// By hand, on a Rockchip board: the recorder with its encoder (src/mpp.cpp) and made-up pictures, as analog's (copied) and as Sim's (in
// buffers of the graphics chip's kind). record_board [SECONDS]: a file of each in $HOME/Videos/fpvNOW, and the processor's time for them.
// Eight colour bars, a white block that moves 8 pixels a picture, and a sound for the first.
#include <fcntl.h>
#include <linux/dma-buf.h>
#include <linux/dma-heap.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <unistd.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <thread>
#include <vector>

#include "../src/fm_sound.h"
#include "../src/gpu_frame.h"
#include "../src/mpp.h"
#include "../src/recorder.h"

namespace fpv {
double now_s() { return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count(); }
double steady_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
const char *raise_priority() { return ""; }
} // namespace fpv

namespace {
constexpr int kW = 720, kH = 576;
constexpr uint8_t kBars[8][3] = {{235, 235, 235}, {200, 200, 20}, {20, 200, 200}, {20, 200, 20}, {200, 20, 200}, {200, 20, 20}, {20, 20, 200}, {20, 20, 20}};

void draw(uint8_t *to, size_t stride, int n, bool bgr) {
  const int at = n * 8 % (kW - 64);
  for (int y = 0; y < kH; y++)
    for (int x = 0; x < kW; x++) {
      const bool block = y >= 256 && y < 320 && x >= at && x < at + 64;
      const uint8_t *c = kBars[x * 8 / kW], white[3] = {255, 255, 255};
      c = block ? white : c;
      uint8_t *p = to + y * stride + 4 * x;
      p[0] = c[bgr ? 2 : 0], p[1] = c[1], p[2] = c[bgr ? 0 : 2], p[3] = 255;
    }
}
double cpu() {
  rusage u{};
  getrusage(RUSAGE_SELF, &u);
  return static_cast<double>(u.ru_utime.tv_sec + u.ru_stime.tv_sec) + 1e-6 * static_cast<double>(u.ru_utime.tv_usec + u.ru_stime.tv_usec);
}
} // namespace

int main(int argc, char **argv) {
  const double seconds = argc > 1 ? std::atof(argv[1]) : 5;
  std::printf("encoder: %s\n", fpv::MppEncoder::there() ? "yes" : "no");
  const int heap = open("/dev/dma_heap/system", O_RDWR | O_CLOEXEC);
  constexpr size_t kStride = (kW + 16) * 4, kSize = kStride * kH; // (wider than the picture, as the graphics chip has it)
  struct Gpu {
    int fd = -1;
    uint8_t *px = nullptr;
  } gpu[8];
  for (Gpu &g : gpu) {
    dma_heap_allocation_data a{};
    a.len = kSize, a.fd_flags = O_RDWR | O_CLOEXEC;
    if (heap >= 0 && ioctl(heap, DMA_HEAP_IOCTL_ALLOC, &a) == 0)
      g.fd = static_cast<int>(a.fd), g.px = static_cast<uint8_t *>(mmap(nullptr, kSize, PROT_READ | PROT_WRITE, MAP_SHARED, g.fd, 0));
  }
  std::vector<std::vector<uint8_t>> made(86, std::vector<uint8_t>(static_cast<size_t>(kW) * kH * 4));
  for (size_t i = 0; i < made.size(); i++)
    draw(made[i].data(), kW * 4, static_cast<int>(i), false);
  fpv::Recorder r;
  for (const bool sim : {false, true}) {
    if (sim && gpu[0].fd < 0)
      return std::puts("no buffers: the second is left out"), 1;
    const auto t0 = std::chrono::steady_clock::now();
    std::vector<int16_t> tone(fpv::FmSound::kBlock);
    size_t heard = 0;
    const double spent = cpu();
    const int n = static_cast<int>(50 * seconds);
    for (int i = -10; i < n; i++) {
      std::this_thread::sleep_until(t0 + std::chrono::milliseconds(20 * (i + 10)));
      const double t = fpv::now_s();
      while (!sim && static_cast<double>(heard) < (i + 10) * 0.02 * fpv::FmSound::kRate) {
        for (int16_t &s : tone)
          s = static_cast<int16_t>(8000 * std::sin(2 * M_PI * 440 / fpv::FmSound::kRate * static_cast<double>(heard++)));
        r.samples(tone.data(), tone.size(), t);
      }
      if (i == 0)
        r.toggle(sim);
      if (i < 0)
        continue;
      if (!sim) {
        r.picture(made[static_cast<size_t>(i) % made.size()], kW, kH, t);
        continue;
      }
      const Gpu &g = gpu[i % 8];
      dma_buf_sync s{DMA_BUF_SYNC_START | DMA_BUF_SYNC_WRITE};
      ioctl(g.fd, DMA_BUF_IOCTL_SYNC, &s);
      draw(g.px, kStride, i, true);
      s.flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE, ioctl(g.fd, DMA_BUF_IOCTL_SYNC, &s);
      auto f = std::make_shared<fpv::GpuFrame>();
      f->fd = g.fd, f->width = kW, f->height = kH, f->stride = kStride, f->format = fpv::kXrgb, f->square = false;
      r.picture(f, fpv::now_s());
    }
    std::printf("%s: %d pictures, %.1f %% of a core (with the drawing or copying here)\n", sim ? "Sim's" : "analog", n, 100 * (cpu() - spent) / seconds);
    r.end();
    for (int k = 0; k < 500 && r.state().said.empty(); k++)
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
}
