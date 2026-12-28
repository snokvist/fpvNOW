// SPDX-License-Identifier: GPL-2.0-only
// The simulator's transmitter (sim/transmitter.h) against the decoder that real ones are watched with: PAL and NTSC are found as
// such, the picture comes out in its colours, its place and its rows; a weaker signal is noisier; one on another channel, or none, is not found.
//   sim_transmitter_test [FOLDER]: the pictures there, as .ppm
#include <chrono>
#include <cmath>
#include <cstdio>
#include <future>
#include <string>
#include <vector>

#include "../sim/transmitter.h"
#include "../src/unpack.h"
#include "fpvdroid/analog.h"

static int failed = 0;
#define CHECK(x) ((x) ? void() : void((failed++, std::printf("%s:%d: %s\n", __FILE__, __LINE__, #x))))

using sim::Transmitter;

namespace {

constexpr int kW = 720, kH = 576;
// Eight colour bars; from row 384 on grey, on it a white block (x 180 .. 220, y 432 .. 480) and a line one row high
std::vector<uint8_t> card(int line_row, int by = 1) { // (by: so many pixels for each)
  std::vector<uint8_t> px(static_cast<size_t>(kW * by) * kH * 4, 255);
  for (int y = 0; y < kH; y++)
    for (int at = 0; at < kW * by; at++) {
      const int x = at / by;
      uint8_t *p = &px[(static_cast<size_t>(y) * kW * by + at) * 4];
      const int bar = 7 - x / 90;
      if (y < 384)
        p[0] = bar & 2 ? 191 : 0, p[1] = bar & 4 ? 191 : 0, p[2] = bar & 1 ? 191 : 0;
      else
        p[0] = p[1] = p[2] = y == line_row || (x >= 180 && x < 220 && y >= 432 && y < 480) ? 235 : 80;
    }
  return px;
}

struct Seen {
  kp::DecoderStats st;
  std::vector<uint8_t> px;
  int w = 0, h = 0;
  double made_s = 0; // the time the transmitter took
  double noise = 0;  // of the grey, from pixel to pixel
  const uint8_t *at(double x, double y) const { return &px[(static_cast<size_t>(y * h) * w + static_cast<size_t>(x * w)) * 4]; } // (0 .. 1)
};

Seen watch(Transmitter::Standard s, double offset, float cn, double seconds, int line_row = -1, const char *out = nullptr, int by = 1) {
  const std::vector<uint8_t> px = card(line_row, by);
  Transmitter tx(s, [&] { return sim::Image{px.data(), kW * by, kH}; });
  Seen r;
  kp::Combiner comb(kp::Combiner::Stream{20e6, -4e6});
  kp::FrontEnd fe(20e6, -4e6, [&](const kp::Frame &f) { r.w = f.width, r.h = f.height, r.px.resize(static_cast<size_t>(f.width) * f.height * 4), f.copy_rows(r.px.data(), f.y0, f.y1); },
                  {}, {.comb = true, .smooth_lines = true});
  constexpr size_t kN = 8192;
  std::vector<uint8_t> words(kN * 8);
  std::vector<std::complex<float>> a(kN), b(kN);
  for (size_t k = 0; k < static_cast<size_t>(seconds * 20e6 / kN); k++) {
    const auto t = std::chrono::steady_clock::now();
    tx.make(kN, offset, {cn, cn}, words.data());
    r.made_s += std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count();
    fpv::unpack(words.data(), kN, a.data(), b.data());
    comb.process(a.data(), b.data(), kN);
    fe.feed(a.data(), kN);
  }
  r.st = fe.stats();
  r.made_s /= seconds;
  if (!r.px.empty()) {
    double sum = 0, sum2 = 0;
    int n = 0;
    for (int y = r.h * 70 / 100; y < r.h * 74 / 100; y++)
      for (int x = r.w / 2; x < r.w * 9 / 10; x++, n++) {
        const double g = r.px[(static_cast<size_t>(y) * r.w + x) * 4 + 1];
        sum += g, sum2 += g * g;
      }
    r.noise = std::sqrt(std::max(0., sum2 / n - sum / n * sum / n));
    if (out)
      if (FILE *f = std::fopen(out, "wb")) {
        std::fprintf(f, "P6 %d %d 255\n", r.w, r.h);
        for (size_t i = 0; i < r.px.size(); i += 4)
          std::fwrite(&r.px[i], 1, 3, f);
        std::fclose(f);
      }
  }
  return r;
}

void say(const char *what, const Seen &r) {
  std::printf("%s: %s %s, %.0f %% locked, %s, sync S/N %.1f, noise %.1f, made in %.0f %% of real time\n", what, r.st.acquiring ? "searching" : "locked", r.st.std_name, 100 * r.st.lock_recent,
              r.st.colour ? "colour" : "grey", r.st.sync_snr, r.noise, 100 * r.made_s);
}

} // namespace

int main(int argc, char **argv) {
  const std::string dir = argc > 1 ? argv[1] : "";
  const auto run = [&](Transmitter::Standard s, double offset, float cn, double seconds, int row, const char *name) {
    return std::async(std::launch::async, [=] { return watch(s, offset, cn, seconds, row, dir.empty() ? nullptr : (dir + "/" + name + ".ppm").c_str()); });
  };
  using enum Transmitter::Standard;
  { // however many samples are asked for at a time, they are the same (the noise, at 60 dB, is less than one step)
    const std::vector<uint8_t> px = card(520);
    const auto made = [&](size_t n) {
      Transmitter tx(Pal, [&] { return sim::Image{px.data(), kW, kH}; });
      std::vector<uint8_t> all;
      for (std::vector<uint8_t> w(n * 8); all.size() < 200000 * 8; all.insert(all.end(), w.begin(), w.end()))
        tx.make(n, -4e6, {60, 60}, w.data());
      std::vector<std::complex<float>> a(200000), b(200000);
      fpv::unpack(all.data(), a.size(), a.data(), b.data());
      return a;
    };
    const auto whole = made(8192);
    for (const size_t n : {8, 264, 1000}) {
      const auto parts = made(n);
      float off = 0;
      for (size_t i = 0; i < whole.size(); i++)
        off = std::max(off, std::abs(parts[i] - whole[i]));
      std::printf("%zu samples at a time: at most %.1f off\n", n, off);
      CHECK(off < 8);
    }
  }
  auto wide = std::async(std::launch::async, [] { return watch(Pal, -4e6, 35, 0.8, 520, nullptr, 2); });
  auto pal = run(Pal, -4e6, 35, 0.8, 520, "pal"), ntsc = run(Ntsc, -4e6, 35, 0.8, 520, "ntsc"), odd = run(Pal, -4e6, 35, 0.8, 521, "pal-odd");
  std::vector<Seen> good;
  good.push_back(pal.get()), good.push_back(ntsc.get()), good.push_back(odd.get());
  { // more pixels than the line has samples: the same picture
    const Seen w = wide.get();
    double off = 0;
    for (size_t i = 0; i < std::min(w.px.size(), good[0].px.size()); i++)
      off += std::abs(w.px[i] - good[0].px[i]);
    off /= static_cast<double>(std::max<size_t>(1, w.px.size()));
    std::printf("1440 pixels wide: %.2f of 255 from 720\n", off);
    CHECK(w.px.size() == good[0].px.size() && !w.px.empty() && off < 2);
  }
  for (int i = 0; i < 3; i++) {
    const Seen &r = good[i];
    say(i == 1 ? "NTSC" : "PAL", r);
    CHECK(!r.st.acquiring && r.st.lock_recent > 0.95f && r.st.colour);
    CHECK(std::string(r.st.std_name) == (i == 1 ? "NTSC" : "PAL"));
    CHECK(std::abs(r.st.line_us - (i == 1 ? 63.5556 : 64)) < 0.005);
    if (r.px.empty())
      continue;
    for (int bar = 0; bar < 8; bar++) {
      const uint8_t *p = r.at((bar + 0.5) / 8, 0.3);
      const int c = 7 - bar, want[3] = {c & 2 ? 191 : 0, c & 4 ? 191 : 0, c & 1 ? 191 : 0};
      for (int k = 0; k < 3; k++)
        if (std::abs(p[k] - want[k]) > 24) { // (as they come out: up to a tenth too strong)
          failed++;
          std::printf("bar %d: %d %d %d, not %d %d %d\n", bar, p[0], p[1], p[2], want[0], want[1], want[2]);
          break;
        }
    }
    CHECK(std::abs(r.at(0.75, 0.72)[1] - 80) < 10);
    // the block: its edges to within two pixels, by where the brightness is half way
    const int y = r.h * 456 / 576;
    int from = 0, to = 0;
    for (int x = r.w / 8; x < r.w / 2; x++) {
      const bool in = r.px[(static_cast<size_t>(y) * r.w + x) * 4 + 1] > 157;
      if (in && !from)
        from = x;
      if (in)
        to = x + 1;
    }
    std::printf("  block %d .. %d of %d\n", from, to, r.w);
    CHECK(std::abs(from - 180. * r.w / kW) < 4 && std::abs(to - 220. * r.w / kW) < 4);
  }
  // Which row each field has: the line is brightest on its own
  for (int i : {0, 2}) {
    const Seen &r = good[i];
    int best = 0;
    for (int y = 505; !r.px.empty() && y < 540; y++)
      if (r.at(0.75, (y + 0.5) / r.h)[1] > r.at(0.75, (best + 0.5) / r.h)[1] || !best)
        best = y;
    std::printf("  line at row %d: seen at %d\n", i ? 521 : 520, best);
    CHECK(best == (i ? 521 : 520));
  }

  auto weak = run(Pal, -4e6, 12, 0.8, -1, "weak"), weaker = run(Pal, -4e6, 6, 0.8, -1, "weaker"), none = run(Pal, -4e6, -30, 0.8, -1, "none"), other = run(Pal, 33e6, 35, 0.8, -1, "other");
  const Seen w = weak.get(), x = weaker.get(), n = none.get(), o = other.get();
  say("12 dB", w), say("6 dB", x), say("no signal", n), say("another channel", o);
  if (!dir.empty())
    for (const float cn : {3.f, 0.f, -3.f, -6.f})
      say(("(" + std::to_string(static_cast<int>(cn)) + " dB)").c_str(), watch(Pal, -4e6, cn, 0.8, -1, (dir + "/cn" + std::to_string(static_cast<int>(cn)) + ".ppm").c_str()));
  CHECK(!w.st.acquiring && w.st.lock_recent > 0.9f);
  CHECK(w.noise > 1.5 * good[0].noise && (x.st.acquiring || x.noise > 1.5 * w.noise));
  CHECK(n.st.acquiring && o.st.acquiring);
  std::printf("%s\n", failed ? "FAILED" : "ok");
  return failed != 0;
}
