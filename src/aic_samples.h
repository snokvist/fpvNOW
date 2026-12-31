// SPDX-License-Identifier: GPL-2.0-only
// An AIC8800D80's samples as its packets have them (waybeam-sdr, src/aic8800_unpack.h: 4+4 bits, a byte a sample), for the decoder: 4 n - 30 of a
// nibble n, a full scale of kAicFull. On a core with 16-bit floats straight into those (radxa/bench/aic8800_halves.h).
#pragma once
#include <complex>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "../radxa/bench/aic8800_halves.h"

namespace fpv {

constexpr float kAicFull = 32;

// Every `each`-th sample of n (each: 1 or a multiple of 4; n: a multiple of 4)
inline void aic_floats(const uint8_t *raw, size_t n, size_t each, std::vector<std::complex<float>> &to) {
  // (where in a word of four bytes a sample's I is; its Q is two bytes before. Two samples share each byte: the first two of the word have the upper nibbles)
  constexpr int kI[4] = {3, 2, 3, 2};
  to.resize(n / each);
  for (size_t k = 0, out = 0; out < to.size(); k += each, out++) {
    const uint8_t *i = raw + (k & ~size_t{3}) + kI[k & 3], *q = i - 2;
    const int down = k & 2 ? 0 : 4;
    to[out] = {static_cast<float>(4 * (*i >> down & 15) - 30), static_cast<float>(4 * (*q >> down & 15) - 30)};
  }
}

} // namespace fpv
