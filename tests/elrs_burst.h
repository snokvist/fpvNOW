// SPDX-License-Identifier: GPL-2.0-only
// A made ExpressLRS burst, for the tests: pay (symbols_from_bytes) as LoRa chirps at f_hz, level 1, in noise of this deviation a
// component; lead: seconds of noise before it, 0.3 ms after it.
#pragma once
#include <cmath>
#include <complex>
#include <cstdint>
#include <random>
#include <vector>

#include "../third_party/wsdr-studio/elrs.h"

namespace studio::elrs {

inline std::vector<std::complex<float>> elrs_burst(const Mode &m, const std::vector<int> &pay, double fs, double f_hz,
                                                   float noise, uint32_t seed, double lead = 0.4e-3) {
  struct Sym {
    int value;
    bool down;
    double len;
  };
  std::vector<Sym> seq;
  for (int i = 0; i < m.preamble; i++)
    seq.push_back({0, false, 1});
  seq.push_back({8, false, 1}), seq.push_back({16, false, 1});
  seq.push_back({0, true, 1}), seq.push_back({0, true, 1}), seq.push_back({0, true, 0.25});
  for (int i = 0; i < m.fine_syms; i++)
    seq.push_back({1, false, 1});
  for (int v : pay)
    seq.push_back({v, false, 1});
  const double T = m.symbol_s();
  const int n = 1 << m.sf;
  double total = lead + 0.3e-3;
  for (const Sym &s : seq)
    total += s.len * T;
  std::vector<std::complex<float>> x(size_t(total * fs));
  std::mt19937 rng(seed);
  std::normal_distribution<float> g(0, noise);
  double ph = 0, t0 = lead;
  size_t k = 0;
  for (size_t i = 0; i < x.size(); i++) {
    const double t = double(i) / fs;
    while (k < seq.size() && t >= t0 + seq[k].len * T)
      t0 += seq[k].len * T, k++;
    std::complex<float> v(g(rng), g(rng));
    if (t >= lead && k < seq.size()) {
      const double u = std::fmod(seq[k].value + (t - t0) * kBw, double(n));
      const double f = (seq[k].down ? kBw / 2 - u * kBw / n : -kBw / 2 + u * kBw / n) + f_hz;
      ph += 2 * M_PI * f / fs;
      v += std::complex<float>(float(std::cos(ph)), float(std::sin(ph)));
    }
    x[i] = v;
  }
  return x;
}

} // namespace studio::elrs
