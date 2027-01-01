// SPDX-License-Identifier: GPL-2.0-only
// A simulator whose pictures go to fpvNOW as they are (sim::Video::Picture): each is there at once and in its own buffer (plain memory here, in place of a
// graphics chip's), both kinds of lines, with its sticks and its fields' time; nothing of it while it gives none, and after it has gone.
#include <sys/mman.h>
#include <unistd.h>

#include <array>

#include <chrono>
#include <cstdio>
#include <functional>
#include <optional>
#include <thread>
#include <vector>

#include "../sim/link.h"
#include "../src/decode.h"
#include "../src/gpu_frame.h"
#include "../src/recorder.h"
#include "../src/sim_card.h"
#include "../src/sound.h"

static int failed = 0;
#define CHECK(x) ((x) ? void() : void((failed++, std::printf("%s:%d: %s\n", __FILE__, __LINE__, #x))))

static bool within(double s, const std::function<bool()> &f) {
  for (const double end = fpv::steady_s() + s; !f(); std::this_thread::sleep_for(std::chrono::milliseconds(1)))
    if (fpv::steady_s() > end)
      return false;
  return true;
}

constexpr uint32_t kSlots = sim::PictureFeed::kSlots;
constexpr size_t kSize = 720 * 4 * 576;
struct Memory { // the buffers
  std::array<int, kSlots> fds;
  std::array<uint8_t *, kSlots> at;
  Memory() {
    for (size_t i = 0; i < kSlots; i++) {
      fds[i] = memfd_create("picture", MFD_CLOEXEC);
      CHECK(ftruncate(fds[i], kSize) == 0);
      at[i] = static_cast<uint8_t *>(mmap(nullptr, kSize, PROT_READ | PROT_WRITE, MAP_SHARED, fds[i], 0));
    }
  }
  ~Memory() {
    for (size_t i = 0; i < kSlots; i++)
      munmap(at[i], kSize), close(fds[i]);
  }
  static sim::Buffers what(int lines) {
    sim::Buffers b{};
    b.width = 720, b.height = lines, b.format = fpv::kXbgr, b.stride = 720 * 4;
    return b;
  }
};
static int first_byte(const fpv::GpuFrame &g) {
  uint8_t b = 0;
  return pread(g.fd, &b, 1, 0) == 1 ? b : -1;
}

int main() {
  const std::string socket = "@fpvnow-plain-test-" + std::to_string(getpid());
  fpv::Sound sound;
  fpv::Recorder rec;
  for (const bool strips : {false, true}) {
    fpv::Picture pic(1, strips, rec, sound);
    fpv::SimCard card(socket, true);
    auto rx = card.open(0, 20, {}, pic);
    fpv::Field f;
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    CHECK(!pic.take(f) && card.plain() == 0 && rx->stats().acquiring); // (and no noise to search in)
    for (const int lines : {576, 480}) {
      std::optional<sim::Link> game;
      game.emplace("Game", lines == 576 ? sim::Transmitter::Standard::Pal : sim::Transmitter::Standard::Ntsc, 5806e6, socket, sim::Link::Air{}, true);
      CHECK(within(3, [&] { return game->connected() && card.game() == "Game"; }));
      const Memory mem;
      game->buffers(Memory::what(lines), mem.fds);
      std::this_thread::sleep_for(std::chrono::milliseconds(60));
      double most = 0;
      int there = 0;
      const double began = fpv::steady_s();
      for (int n = 1; n <= 50; n++) { // (each another grey)
        game->wait_field(game->fields(), std::chrono::steady_clock::now() + std::chrono::milliseconds(100));
        const uint32_t slot = static_cast<uint32_t>(n) % kSlots;
        mem.at[slot][0] = static_cast<uint8_t>(n);
        const double t = fpv::steady_s();
        game->finished(slot);
        if (within(0.1, [&] { return card.take(f); })) {
          most = std::max(most, fpv::steady_s() - t);
          there += f.gpu && f.gpu->width == 720 && f.gpu->height == lines && f.gpu->format == fpv::kXbgr && !f.gpu->square && first_byte(*f.gpu) == n && f.t_first > 0;
        }
      }
      const double took = fpv::steady_s() - began;
      CHECK(there == 50);
      CHECK(took > 50 * (lines == 576 ? 0.02 : 0.0166) * 0.9 && took < 1.6); // (the fields' time)
      CHECK(card.plain() > 30 && card.plain() < 90 && card.plain_lines() == lines);
      game->wide(true);
      fpv::RcChannels c{};
      c.heard = true;
      std::fill(c.ch.begin(), c.ch.end(), 992);
      c.ch[0] = 1811;
      card.sticks(c);
      CHECK(within(1, [&] { return card.wide() && game->sticks().heard && game->sticks().ch[0] > 0.9f; }));
      std::printf("%d lines%s: %d of 50 there, the slowest after %.1f ms\n", lines, strips ? ", strips" : "", there, 1e3 * most);
      game->finished(kSlots); // (there is no such one)
      CHECK(!within(0.05, [&] { return card.take(f); }));
      game->buffers(Memory::what(577), mem.fds); // (not of this size: what is known stays, and nothing in the new ones is shown)
      std::this_thread::sleep_for(std::chrono::milliseconds(60));
      game->finished(1);
      CHECK(!within(0.05, [&] { return card.take(f); }));
      game.reset();
      CHECK(within(2, [&] { return card.game().empty() && card.plain() == 0; }));
      CHECK(f.gpu && first_byte(*f.gpu) == 50); // (what is still shown stays)
    }
    std::optional<sim::Link> game;
    game.emplace("Game", sim::Transmitter::Standard::Pal, 5806e6, socket, sim::Link::Air{}, true);
    CHECK(within(3, [&] { return game->connected(); }));
    const Memory mem;
    game->buffers(Memory::what(576), mem.fds);
    for (int k = 0; k < 20; k++) { // (Sim is left in the middle of it)
      game->finished(static_cast<uint32_t>(k) % kSlots);
      if (k == 10)
        rx.reset();
      std::this_thread::sleep_for(std::chrono::milliseconds(3));
    }
  }
  std::printf("%s\n", failed ? "FAILED" : "ok");
  return failed != 0;
}
