// SPDX-License-Identifier: GPL-2.0-only
// A simulator whose pictures go to fpvNOW as they are (sim::Video::Picture): each is there whole and at once, both kinds of lines, with its sticks and
// its fields' time; nothing of it while it gives none, and after it has gone.
#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <functional>
#include <optional>
#include <thread>
#include <vector>

#include "../sim/link.h"
#include "../src/decode.h"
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
      std::vector<uint8_t> px(720 * 576 * 4);
      double most = 0;
      int there = 0;
      const double began = fpv::steady_s();
      for (int n = 1; n <= 50; n++) { // (each another grey, and its last row another again)
        game->wait_field(game->fields(), std::chrono::steady_clock::now() + std::chrono::milliseconds(100));
        std::fill(px.begin(), px.end(), static_cast<uint8_t>(n));
        std::fill_n(px.begin() + (lines - 1) * 720 * 4, 720 * 4, static_cast<uint8_t>(200 + n));
        const double t = fpv::steady_s();
        game->picture(px.data(), 720, lines);
        if (within(0.1, [&] { return pic.take(f); })) {
          most = std::max(most, fpv::steady_s() - t);
          there += f.width == 720 && f.height == lines && f.px[4] == n && f.px[static_cast<size_t>((lines - 1) * 720 * 4)] == 200 + n && f.t_first > 0;
        }
      }
      const double took = fpv::steady_s() - began;
      CHECK(there == 50);
      CHECK(took > 50 * (lines == 576 ? 0.02 : 0.0166) * 0.9 && took < 1.6); // (the fields' time)
      CHECK(card.plain() > 30 && card.plain() < 90);
      game->wide(true);
      fpv::RcChannels c{};
      c.heard = true;
      std::fill(c.ch.begin(), c.ch.end(), 992);
      c.ch[0] = 1811;
      card.sticks(c);
      CHECK(within(1, [&] { return card.wide() && game->sticks().heard && game->sticks().ch[0] > 0.9f; }));
      std::printf("%d lines%s: %d of 50 there, the slowest after %.1f ms\n", lines, strips ? ", strips" : "", there, 1e3 * most);
      game->picture(px.data(), 640, lines), game->picture(px.data(), 720, 577); // (not of this size: left out)
      CHECK(!within(0.05, [&] { return pic.take(f); }));
      game.reset();
      CHECK(within(2, [&] { return card.game().empty() && card.plain() == 0; }));
    }
    std::optional<sim::Link> game;
    game.emplace("Game", sim::Transmitter::Standard::Pal, 5806e6, socket, sim::Link::Air{}, true);
    CHECK(within(3, [&] { return game->connected(); }));
    const std::vector<uint8_t> px(720 * 576 * 4, 9);
    for (int k = 0; k < 20; k++) { // (Sim is left in the middle of it)
      game->picture(px.data(), 720, 576);
      if (k == 10)
        rx.reset();
      std::this_thread::sleep_for(std::chrono::milliseconds(3));
    }
  }
  std::printf("%s\n", failed ? "FAILED" : "ok");
  return failed != 0;
}
