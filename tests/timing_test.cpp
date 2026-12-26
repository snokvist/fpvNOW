// SPDX-License-Identifier: GPL-2.0-only
// The delays summed up (src/timing.h): the same words as from all of them sorted, for any number, and no more memory for more.
#include <cstdio>
#include <random>

#include "../src/timing.h"

static int g_fail = 0;
#define CHECK(c)                                                 \
  do {                                                           \
    if (!(c)) {                                                  \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);   \
      g_fail++;                                                  \
    }                                                            \
  } while (0)

static std::string sorted(std::vector<double> v) {
  std::sort(v.begin(), v.end());
  const auto at = [&](double q) { return 1e3 * v[std::min(v.size() - 1, static_cast<size_t>(q * static_cast<double>(v.size())))]; };
  char b[96];
  std::snprintf(b, sizeof b, "median %5.1f, 90 %% %5.1f, max %5.1f ms", at(0.5), at(0.9), 1e3 * v.back());
  return b;
}

int main() {
  CHECK(fpv::Spread{}.ms() == "-");
  std::mt19937 g(1);
  for (const size_t n : {1, 2, 3, 10, 11, 1000, 100000})
    for (const double mean : {0.0004, 0.009, 0.08, 0.7}) {
      std::exponential_distribution<double> d(1 / mean);
      fpv::Spread s;
      std::vector<double> v;
      for (size_t i = 0; i < n; i++)
        v.push_back(std::min(0.9999, d(g))), s.add(v.back());
      CHECK(s.ms() == sorted(v));
    }
  fpv::Spread s;
  const size_t bytes = s.count.capacity();
  for (int i = 0; i < 1000000; i++)
    s.add(i % 3 ? 0.004 : i % 2 ? -5 : 7200); // (and a clock that was set, either way)
  CHECK(s.count.capacity() == bytes && s.ms() == "median   4.0, 90 % 1000.0, max 7200000.0 ms");
  return g_fail ? 1 : 0;
}
