// SPDX-License-Identifier: GPL-2.0-only
// A transmitter to try fpvNOW's --sim with, no game needed: a moving test picture, sent as analog video.
//   fake_vtx [--ntsc] [--mhz 5806] [--cn DB | --range] [--seconds S] [--socket @NAME]
// --cn: the signal over the noise (default 40; under 0 it breaks up). --range: away and back again, every 20 s
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

#include "link.h"

namespace {

std::atomic<bool> g_stop{false};
constexpr int kW = 720;

// A sky and a ground that roll, a ring to fly at, colour bars, and a block that crosses the picture once a second
void draw(std::vector<uint8_t> &px, int h, double t) {
  const float roll = 0.35f * static_cast<float>(std::sin(0.8 * t)), c = std::cos(roll), s = std::sin(roll);
  const float ring = 60 + 140 * static_cast<float>(std::fmod(t, 3.0) / 3);
  const int block = static_cast<int>(std::fmod(t, 1.0) * (kW - 40));
  for (int y = 0; y < h; y++)
    for (int x = 0; x < kW; x++) {
      uint8_t *p = &px[(static_cast<size_t>(y) * kW + static_cast<size_t>(x)) * 4];
      const float dx = static_cast<float>(x - kW / 2), dy = (static_cast<float>(y) - static_cast<float>(h) / 2) * 576 / static_cast<float>(h);
      const float v = c * dy - s * dx, u = c * dx + s * dy, r = std::sqrt(dx * dx + dy * dy);
      const auto put = [&](int a, int b, int d) { p[0] = static_cast<uint8_t>(a), p[1] = static_cast<uint8_t>(b), p[2] = static_cast<uint8_t>(d), p[3] = 255; };
      if (y > h * 7 / 8) {
        const int bar = 7 - x * 8 / kW;
        put(bar & 2 ? 191 : 0, bar & 4 ? 191 : 0, bar & 1 ? 191 : 0);
      } else if (y > h * 13 / 16) {
        const int l = x >= block && x < block + 40 ? 235 : 16;
        put(l, l, l);
      } else if (std::abs(r - ring) < 5 + ring / 25) {
        put(255, 95, 31);
      } else if (v < 0) {
        put(90 + static_cast<int>(-v / 6), 140 + static_cast<int>(-v / 6), 215);
      } else { // (a chequered ground, the nearer the larger)
        const float z = 4000 / (v + 8);
        const bool on = (static_cast<int>(std::floor(z / 40 + 3 * t)) + static_cast<int>(std::floor(u * z / 4000))) & 1;
        on ? put(70, 120, 50) : put(95, 145, 65);
      }
    }
}

} // namespace

int main(int argc, char **argv) {
  using Standard = sim::Transmitter::Standard;
  Standard standard = Standard::Pal;
  double mhz = 5806, cn = 40, seconds = 0;
  bool range = false;
  std::string socket = sim::kSocket;
  for (int i = 1; i < argc; i++) {
    const std::string a = argv[i];
    const bool more = i + 1 < argc;
    if (a == "--ntsc") standard = Standard::Ntsc;
    else if (a == "--range") range = true;
    else if (a == "--mhz" && more) mhz = std::atof(argv[++i]);
    else if (a == "--cn" && more) cn = std::atof(argv[++i]);
    else if (a == "--seconds" && more) seconds = std::atof(argv[++i]);
    else if (a == "--socket" && more && argv[i + 1][0] == '@') socket = argv[++i];
    else {
      std::fprintf(stderr, "usage: fake_vtx [--ntsc] [--mhz 5806] [--cn DB | --range] [--seconds S] [--socket @NAME]\n");
      return 2;
    }
  }
  for (int sig : {SIGINT, SIGTERM, SIGHUP})
    std::signal(sig, [](int) { g_stop = true; });
  const int h = standard == Standard::Pal ? 576 : 480;
  sim::Link link("Test picture", standard, mhz * 1e6, socket);
  std::vector<uint8_t> px(static_cast<size_t>(kW * h) * 4);
  const auto start = std::chrono::steady_clock::now();
  bool was = false;
  std::string said;
  std::fprintf(stderr, "%s on %.0f MHz, for: fpvnow --sim --mhz %.0f\n", standard == Standard::Pal ? "PAL" : "NTSC", mhz, mhz);
  for (uint64_t field = ~0ull; !g_stop;) {
    const double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    if (seconds > 0 && t > seconds)
      break;
    if (range)
      cn = 13 + 22 * std::cos(2 * 3.14159265 * t / 20); // (35 .. -9)
    link.signal(static_cast<float>(cn), static_cast<float>(cn));
    if (link.connected() != was)
      std::fprintf(stderr, (was = !was) ? "fpvNOW is there\n" : "fpvNOW is gone\n");
    if (const std::string p = link.problem(); p != said && !(said = p).empty())
      std::fprintf(stderr, "%s\n", p.c_str());
    if (const uint64_t f = link.fields(); f != field && was) { // (one picture a field)
      field = f;
      draw(px, h, t);
      link.picture(px.data(), kW, h);
    } else {
      std::this_thread::sleep_for(std::chrono::milliseconds(was ? 1 : 50));
    }
  }
  std::fprintf(stderr, "%llu fields sent, fell behind %llu times\n", static_cast<unsigned long long>(link.fields()), static_cast<unsigned long long>(link.late()));
}
