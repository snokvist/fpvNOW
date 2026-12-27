// SPDX-License-Identifier: GPL-2.0-only
// unpack(): each number's every value, and blocks of any length and any other bits, as waybeam-sdr's own functions give them.
#include <cstdio>
#include <random>
#include <vector>

#include "../src/unpack.h"

int main() {
  std::vector<uint64_t> w;
  for (int v = 0; v < 4096; v++) // (every value in every place, beside others; either of a pair)
    for (int at = 0; at < 4; at++)
      w.push_back(uint64_t(v) << 12 * at), w.push_back(~(uint64_t(v) << 12 * at));
  std::mt19937_64 g(1);
  for (int i = 0; i < 100001; i++)
    w.push_back(g());
  int bad = 0;
  std::vector<std::complex<float>> a(w.size() + 1), b(a.size());
  for (size_t n : {w.size(), w.size() - 1, size_t(0), size_t(1), size_t(2), size_t(3)}) {
    std::fill(a.begin(), a.end(), 0.5f), std::fill(b.begin(), b.end(), 0.5f);
    fpv::unpack(reinterpret_cast<const uint8_t *>(w.data()), n, a.data(), b.data());
    for (size_t k = 0; k < n; k++)
      bad += a[k] != std::complex<float>(float(wsdr::la_i(w[k])), float(wsdr::la_q(w[k]))) || b[k] != std::complex<float>(float(wsdr::path_b_i(w[k])), float(wsdr::path_b_q(w[k])));
    bad += a[n] != 0.5f || b[n] != 0.5f; // (nothing after them)
  }
  std::printf("%d wrong\n", bad);
  return bad > 0;
}
