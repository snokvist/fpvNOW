// SPDX-License-Identifier: GPL-2.0-only
// FmSound: a transmitter's sound at 6.5 MHz and at 6.0, silence where there is none, and what bursts of interference and lost
// samples leave of it. The signal is made here: a picture and a sound carrier, on a carrier's frequency, with noise.
#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdio>
#include <future>
#include <random>
#include <vector>

#include "../src/fm_sound.h"

namespace {

int bad = 0;
void check(bool ok, const char *what, double v) {
  std::printf("%s %s: %.2f\n", ok ? "ok  " : "FAIL", what, v);
  bad += !ok;
}

constexpr double kFs = 20e6, kPi = 3.14159265358979323846;
struct Signal {
  double carrier = 6.5e6, sound = 0.45, cnr = 40; // (sound: the carrier's height, MHz; 0: none)
  double burst_ms = 0, every_ms = 20;             // noise as strong as the signal, so long, so often
};

// The discriminator's output (MHz), secs of it: a 1 kHz tone of half the full swing
std::vector<float> make(const Signal &c, double secs) {
  std::mt19937 g(7);
  std::normal_distribution<float> n01;
  std::uniform_real_distribution<float> u;
  std::vector<float> d(static_cast<size_t>(secs * kFs));
  const auto level = [](double db) { return static_cast<float>(std::pow(10., -db / 20) / std::sqrt(2.)); };
  const float noise = level(c.cnr), burst = level(0);
  const size_t len = static_cast<size_t>(c.burst_ms * 20e3), every = static_cast<size_t>(c.every_ms * 20e3);
  double phase = 0, sound = 0;
  float y1 = 0, y2 = 0, bar[24];
  std::complex<float> before(1, 0);
  for (size_t i = 0; i < d.size(); i++) {
    const int at = static_cast<int>(i % 1280);
    if (at == 0)
      for (float &b : bar) b = u(g);
    const float v = at < 94 ? -2.7f : at < 210 || at > 1240 ? -0.9f : -0.9f + 4.2f * bar[(at - 210) / 43] + 0.6f * static_cast<float>(std::sin(2 * kPi * std::fmod(4433618.75 / kFs * static_cast<double>(i), 1.)));
    y1 += 0.65f * (v - y1), y2 += 0.65f * (y1 - y2);
    sound = std::fmod(sound + 2 * kPi * (c.carrier + 25e3 * std::sin(2 * kPi * 1000 * static_cast<double>(i) / kFs)) / kFs, 2 * kPi);
    phase = std::fmod(phase + 2 * kPi * (y2 + c.sound * std::cos(sound)) * 1e6 / kFs, 2 * kPi);
    std::complex<float> z(std::polar(1., phase));
    z += noise * std::complex<float>(n01(g), n01(g));
    if (len && i % every < len) z += burst * std::complex<float>(n01(g), n01(g));
    d[i] = static_cast<float>(std::arg(z * std::conj(before)) * kFs / (2 * kPi) / 1e6);
    before = z;
  }
  return d;
}

struct Heard {
  double tone = -120, silent = 1; // the tone over all else (dB), the share of silent blocks: from 0.5 s on
};
Heard hear(const std::vector<float> &d, size_t lose = 0, size_t each = 400000) { // (lose: so many samples of each so many)
  fpv::FmSound f;
  std::vector<double> a;
  int blocks = 0, quiet = 0, n = 0;
  const auto out = [&](const auto &b, bool silent) {
    if (n++ < 50) return;
    blocks++, quiet += silent;
    a.insert(a.end(), b.begin(), b.end());
  };
  for (size_t i = 0; i + 4096 <= d.size(); i += 4096) {
    size_t from = 0;
    if (lose && i / each != (i + 4096) / each) from = lose, f.skip(lose);
    f.feed(d.data() + i + from, 4096 - from, out);
  }
  Heard h;
  if (!blocks) return h;
  h.silent = static_cast<double>(quiet) / blocks;
  double s = 0, c = 0, mean = 0, rest = 0;
  for (double v : a) mean += v / static_cast<double>(a.size());
  const auto turn = [](size_t i) { return 2 * kPi * 1000 * static_cast<double>(i) / fpv::FmSound::kRate; };
  for (size_t i = 0; i < a.size(); i++) s += (a[i] - mean) * std::sin(turn(i)) * 2 / static_cast<double>(a.size()), c += (a[i] - mean) * std::cos(turn(i)) * 2 / static_cast<double>(a.size());
  for (size_t i = 0; i < a.size(); i++) rest += std::pow(a[i] - mean - s * std::sin(turn(i)) - c * std::cos(turn(i)), 2) / static_cast<double>(a.size());
  h.tone = 10 * std::log10(((s * s + c * c) / 2 + 1e-9) / (rest + 1e-9));
  return h;
}

} // namespace

int main() {
  const auto of = [](const Signal &c, double secs) { return std::async(std::launch::async, [=] { return hear(make(c, secs)); }); };
  auto six_ = of({.carrier = 6.0e6}, 0.8), none_ = of({.sound = 0}, 1.2), hiss_ = of({.sound = 0, .cnr = 8}, 1.2), noisy_ = of({.cnr = 14}, 0.8);
  auto weak_ = of({.cnr = 9}, 0.8);
  auto shorts_ = of({.cnr = 30, .burst_ms = 0.05, .every_ms = 5}, 0.8), longs_ = of({.cnr = 30, .burst_ms = 0.3}, 0.8);
  const std::vector<float> clean = make({}, 0.8);
  check(hear(clean).tone > 55, "the sound at 6.5 MHz, dB", hear(clean).tone);
  const Heard six = six_.get(), noisy = noisy_.get(), shorts = shorts_.get(), longs = longs_.get(), none = none_.get(), hiss = hiss_.get();
  check(six.tone > 55 && six.silent == 0, "... and at 6.0, found within 0.5 s", six.tone);
  check(none.silent == 1, "none there: silent", none.silent);
  check(hiss.silent == 1, "... and in noise", hiss.silent);
  check(noisy.tone > 34 && noisy.silent == 0, "a noisy signal, dB", noisy.tone);
  const Heard weak = weak_.get();
  check(weak.tone > 25 && weak.silent == 0, "a noisier one, dB", weak.tone);
  check(shorts.tone > 38 && shorts.silent == 0, "short bursts of interference, dB", shorts.tone);
  check(longs.tone > 21 && longs.silent == 0, "longer ones, dB", longs.tone);
  for (size_t n : {50, 1600, 1637}) {
    const Heard lost = hear(clean, n);
    check(lost.tone > 30 && lost.silent == 0, "samples lost each 20 ms, dB", lost.tone);
  }
  // A dropout: the sound is back soon after the signal, wherever it was being looked for meanwhile
  {
    const std::vector<float> noise = make({.sound = 0, .cnr = -20}, 0.8);
    int latest = 0;
    for (int ms = 300; ms <= 700; ms += 50) {
      fpv::FmSound s;
      int first = -1, n = 0;
      const auto all = [&](const std::vector<float> &d, size_t len, const auto &out) {
        for (size_t i = 0; i + 4000 <= len; i += 4000) s.feed(d.data() + i, 4000, out);
      };
      const auto none = [](const auto &, bool) {};
      all(clean, 4000000, none), all(noise, static_cast<size_t>(ms) * 20000, none);
      all(clean, 10000000, [&](const auto &, bool silent) { if (!silent && first < 0) first = n; n++; });
      latest = std::max(latest, first < 0 ? 1000 : 10 * first);
    }
    check(latest <= 60, "back after a dropout, ms at most", latest);
  }
  // Samples lost, 40 to 60 ms of them at once: no more silence than they are
  {
    int most = 0;
    for (int ms = 40; ms <= 60; ms += 10)
      for (size_t phase = 0; phase < 4; phase++) {
        fpv::FmSound s;
        int quiet = 0, n = 0;
        for (size_t i = 0; i + 4000 <= 12000000; i += 4000) {
          if (i == 6000000 + phase * 48000) s.skip(static_cast<size_t>(ms) * 20000);
          s.feed(clean.data() + i, 4000, [&](const auto &, bool silent) { quiet += n++ >= 20 && silent; });
        }
        most = std::max(most, 10 * quiet - ms);
      }
    check(most <= 20, "a hole in the samples, ms of silence more than it", most);
  }
  // nothing it is given keeps it from going on
  fpv::FmSound f;
  std::vector<float> nan(8192, NAN);
  int heard = 0;
  f.feed(nan.data(), nan.size(), [](const auto &, bool) {});
  for (size_t i = 0; i + 4096 <= clean.size(); i += 4096)
    f.feed(clean.data() + i, 4096, [&](const auto &, bool silent) { heard += !silent; });
  check(heard > 50, "goes on after NaNs, blocks", heard);
  return bad != 0;
}
