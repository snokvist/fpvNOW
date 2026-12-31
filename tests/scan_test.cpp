// SPDX-License-Identifier: GPL-2.0-only
// The scan (src/scan.h). At 40 MS/s: a strong transmitter's copies are not taken for others, others beside it are found. Of a card that gives 20 MS/s: every channel is looked at where a picture is watched from, noise is no
// video, and of transmitters on every channel (the simulator's, several at once) each is found, once, and nothing beside them.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <future>
#include <random>
#include <semaphore>
#include <string>
#include <thread>

#include <fpvdroid/analog.h>

#include "../sim/transmitter.h"
#include "../src/scan.h"
#include "../src/unpack.h"

// What is wrong with a scan of transmitters on these channels, all but the first so many dB under it; folds_db: what is beside a step is in it as well,
// 20 MHz off, so much weaker (0: not)
static std::string scan(const std::vector<const kp::FpvChannel *> &on, float weaker = 0, float folds_db = 0) {
  constexpr size_t kN = 8192;
  std::vector<uint8_t> grey(720 * 576 * 4, 120);
  std::vector<sim::Transmitter> tx;
  for (size_t i = 0; i < on.size(); i++)
    tx.emplace_back(sim::Transmitter::Standard::Pal, [&] { return sim::Image{grey.data(), 720, 576}; });
  std::vector<uint8_t> words(kN * 8);
  std::vector<std::complex<float>> a(kN), b(kN), sum(kN);
  fpv::Scanner s;
  s.start(fpv::Scanner::kSlowFs);
  for (double hz = s.next(); hz > 0; hz = s.next())
    for (uint64_t k = 0;; k++) {
      std::fill(sum.begin(), sum.end(), std::complex<float>{});
      for (size_t i = 0; i < on.size(); i++) {
        double off = on[i]->mhz * 1e6 - hz;
        const bool folded = folds_db > 0 && std::abs(off) > 11e6 && std::abs(off) < 29e6;
        if (folded)
          off -= std::copysign(20e6, off);
        if (std::abs(off) > 19e6 && i > 0) // (nothing of it in the step; the first one's noise is the air's)
          continue;
        const float level = folded ? std::pow(10.f, -folds_db / 20) : i == 0 ? 1 : std::pow(10.f, -weaker / 20); // (its noise with it: as the strong one lifts it)
        tx[i].make(kN, off, {35, 35}, words.data());
        fpv::unpack(words.data(), kN, a.data(), b.data());
        for (size_t n = 0; n < kN; n++)
          sum[n] += a[n] * level;
      }
      if (s.take(sum.data(), kN, k, hz))
        break;
    }
  std::string wrong;
  for (const kp::FpvChannel *c : on)
    if (std::none_of(s.found().begin(), s.found().end(), [&](const auto &f) { return std::abs(f.mhz - c->mhz) < 2; }))
      wrong += std::string(" ") + c->name + " not found";
  for (const auto &f : s.found())
    if (std::none_of(on.begin(), on.end(), [&](const auto *c) { return std::abs(f.mhz - c->mhz) < 2; }))
      wrong += " " + std::to_string(f.mhz) + " is nobody's";
  return wrong + (s.found().size() == on.size() ? "" : " (" + std::to_string(s.found().size()) + " found of " + std::to_string(on.size()) + ")");
}

// ... at 40 MS/s, one of the simulator's at twice its rate. The receiver's filter as MEASURED on an MT7922: 10 dB down 26 MHz off, 22 dB at 33, and what is
// left over 20 MHz off is folded in
static std::string scan40(const std::vector<const kp::FpvChannel *> &on, float weaker) {
  constexpr size_t kN = 8192, kTaps = 31;
  std::vector<uint8_t> grey(720 * 576 * 4, 120), words(kN * 8);
  std::vector<sim::Transmitter> tx;
  for (size_t i = 0; i < on.size(); i++)
    tx.emplace_back(sim::Transmitter::Standard::Pal, [&] { return sim::Image{grey.data(), 720, 576}; });
  float taps[kTaps];
  for (size_t k = 0; k < kTaps; k++) {
    const double x = static_cast<double>(k) - 15;
    taps[k] = static_cast<float>((x == 0 ? 1 : std::sin(M_PI * x / 2) / (M_PI * x / 2)) * (0.5 + 0.5 * std::cos(M_PI * x / 16)));
  }
  std::mt19937 dice(2);
  std::normal_distribution<float> noise(0, 1);
  std::vector<std::complex<float>> a(kN), b(kN), sum(2 * kN);
  std::vector<std::vector<std::complex<float>>> wide(on.size(), std::vector<std::complex<float>>(kTaps + 2 * kN));
  std::vector<double> turn(on.size());
  fpv::Scanner s;
  s.start(fpv::Scanner::kFs);
  for (double hz = std::round(s.next() / 5e6) * 5e6; hz > 0; hz = std::round(s.next() / 5e6) * 5e6)
    for (uint64_t k = 0;; k++) {
      for (auto &x : sum)
        x = {noise(dice), noise(dice)};
      for (size_t i = 0; i < on.size(); i++) {
        const double off = on[i]->mhz * 1e6 - hz, far = std::max(0., std::abs(off) / 1e6 - 20.5) * 1.7;
        if (far > 45)
          continue;
        const float level = static_cast<float>(std::pow(10., -(far + (i ? weaker : 0)) / 20));
        tx[i].make(kN, 0, {45, 45}, words.data());
        fpv::unpack(words.data(), kN, a.data(), b.data());
        auto &w = wide[i];
        std::copy(w.end() - kTaps, w.end(), w.begin());
        for (size_t n = 0; n < kN; n++)
          w[kTaps + 2 * n] = a[n] * level, w[kTaps + 2 * n + 1] = 0;
        for (size_t n = 0; n < 2 * kN; n++, turn[i] = std::fmod(turn[i] + off / 40e6, 1)) {
          std::complex<float> y = 0;
          for (size_t t = 0; t < kTaps; t++)
            y += w[n + 1 + t] * taps[t];
          sum[n] += y * std::complex<float>(std::polar(1.0, 2 * M_PI * turn[i]));
        }
      }
      if (s.take(sum.data(), 2 * kN, k, hz))
        break;
    }
  std::string wrong;
  for (const kp::FpvChannel *c : on)
    if (std::none_of(s.found().begin(), s.found().end(), [&](const auto &f) { return std::abs(f.mhz - c->mhz) < 2.5; }))
      wrong += std::string(" ") + c->name + " not found";
  for (const auto &f : s.found())
    if (std::none_of(on.begin(), on.end(), [&](const auto *c) { return std::abs(f.mhz - c->mhz) < 2.5; }))
      wrong += " " + std::to_string(f.mhz) + " is nobody's";
  return wrong;
}

int main() {
  int failed = 0;
  const auto check = [&](bool ok, const char *what) { failed += !ok, ok ? 0 : std::printf("FAIL %s\n", what); };
  const std::vector<double> plan = fpv::Scanner::channel_plan();
  for (const kp::FpvChannel &c : kp::fpv_channels()) {
    bool in = false;
    for (const double hz : plan)
      in |= std::abs(c.mhz * 1e6 - hz) >= 2.5e6 && std::abs(c.mhz * 1e6 - hz) <= 5e6;
    check(in, c.name);
  }
  for (const double hz : plan)
    check(std::fmod(hz, 5e6) == 0, "a step off the chip's 5 MHz");
  fpv::Scanner s;
  s.start(fpv::Scanner::kSlowFs);
  std::mt19937 dice(1);
  std::normal_distribution<float> noise(0, 20);
  std::vector<std::complex<float>> bank(8192);
  int steps = 0;
  for (double hz = s.next(); hz > 0; hz = s.next(), steps++)
    for (uint64_t k = 0;; k++) {
      for (auto &x : bank)
        x = {noise(dice), noise(dice)};
      if (s.take(bank.data(), bank.size(), k, hz))
        break;
      if (k > 400)
        return std::printf("FAIL a step does not end\n"), 1;
    }
  check(steps == static_cast<int>(plan.size()) && steps == s.steps() && s.found().empty(), "noise");
  // R and L all at once; the other bands' channels are 19 or 20 MHz apart: every other one
  std::vector<std::vector<const kp::FpvChannel *>> groups;
  for (const char band : std::string("RLABEF"))
    for (int half = 0; half < (band == 'R' || band == 'L' ? 1 : 2); half++) {
      groups.emplace_back();
      for (const kp::FpvChannel &c : kp::fpv_channels())
        if (c.name[0] == band && (band == 'R' || band == 'L' || (c.name[1] - '1') % 2 == half))
          groups.back().push_back(&c);
    }
  std::vector<std::future<std::string>> runs;
  std::counting_semaphore<> cores(std::max(1u, std::thread::hardware_concurrency())); // (all at once take over 1 GB)
  const auto run = [&](auto one) { runs.push_back(std::async(std::launch::async, [&cores, one] {
    cores.acquire();
    const std::string wrong = one();
    return cores.release(), wrong;
  })); };
  for (const auto &g : groups)
    run([&g] { return scan(g); });
  run([&] { return scan({groups[0][5], groups[0][3]}, 20); }); // (R4, far weaker than R6)
  run([&] { return scan({groups[0][5]}, 0, 28); }); // (R6, folded into the steps beside it)
  const auto channel = [](const char *name) { return &*std::find_if(kp::fpv_channels().begin(), kp::fpv_channels().end(), [&](const kp::FpvChannel &c) { return std::string(name) == c.name; }); };
  const auto wide = [&](std::vector<const kp::FpvChannel *> on, float weaker) { run([on, weaker] { return scan40(on, weaker); }); };
  for (const kp::FpvChannel *c : groups[0]) // (each of Raceband's by itself: its copies)
    wide({c}, 0);
  wide({channel("F6"), channel("F4")}, 15); // (40 MHz apart, where a copy would be: but it is there)
  wide({channel("R6"), channel("R5")}, 15);
  for (size_t i = 0; i < runs.size(); i++)
    if (const std::string wrong = runs[i].get(); !wrong.empty())
      failed++, std::printf("FAIL transmitters, group %zu:%s\n", i, wrong.c_str());
  return failed ? 1 : 0;
}
