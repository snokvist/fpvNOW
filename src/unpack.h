// SPDX-License-Identifier: GPL-2.0-only
// The receivers' two-antenna words to floats: 64 bits a sample, path A's I and Q and path B's in the low 48, 12 bits each,
// signed (waybeam-sdr's la_i, la_q, path_b_i, path_b_q; tests/unpack_test.cpp holds this to them).
#pragma once
#include <bit>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "stream_cu.h"

namespace fpv {

inline void unpack(const uint8_t *p, size_t n, std::complex<float> *a, std::complex<float> *b) {
#ifdef __AVX2__
  constexpr size_t kBytes = 32;
#else
  constexpr size_t kBytes = 16;
#endif
  constexpr size_t kStep = kBytes / 8; // (samples at a time)
  typedef uint64_t W __attribute__((vector_size(kBytes)));
  typedef int32_t I __attribute__((vector_size(kBytes)));
  typedef float F __attribute__((vector_size(kBytes)));
  // Two samples at a time, or four: each number to the top of 32 bits, I's in the low half of its word and Q's in the high one, and
  // down again with its sign
  const auto put = [](W i, W q, std::complex<float> *to) {
    const W low = W{} + 0xffffffffu;
    const F f = __builtin_convertvector(reinterpret_cast<I>((i & low) | (q & ~low)) >> 20, F);
    std::memcpy(static_cast<void *>(to), &f, sizeof f);
  };
  size_t k = 0;
  if constexpr (std::endian::native == std::endian::little)
    for (; k + kStep <= n; k += kStep) {
      W w;
      std::memcpy(&w, p + 8 * k, sizeof w);
      put(w << 20, w << 40, a + k);
      put(w >> 4, w << 16, b + k);
    }
  for (; k < n; k++) {
    uint64_t w;
    std::memcpy(&w, p + 8 * k, 8);
    a[k] = {static_cast<float>(wsdr::la_i(w)), static_cast<float>(wsdr::la_q(w))};
    b[k] = {static_cast<float>(wsdr::path_b_i(w)), static_cast<float>(wsdr::path_b_q(w))};
  }
}

} // namespace fpv
