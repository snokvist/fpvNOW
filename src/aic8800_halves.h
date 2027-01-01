// SPDX-License-Identifier: GPL-2.0-only
// The AIC8800D80's samples as its program packs them (waybeam-sdr, aic8800/firmware/stream.c and src/aic8800_unpack.h:
// one byte a sample, 4 bits of I and 4 of Q; four samples are a word, from the top nibble down I0 I2 I1 I3 Q0 Q2 Q1 Q3; a
// nibble n stands for 16 n - 120), straight to what fpvDROID's demod() takes on a core with 16-bit floats: an IqBlock of
// those (iq_block.h), every I and every Q, a nibble as 4 n - 30. That is a full scale of 32 (DecoderOpts::full_scale),
// which is the size demod()'s mixer brings its samples to anyway (demodulator.cpp, kFullScale), so that with the carrier in
// the middle of the stream it has nothing to do. Two table look-ups a sample's I, two its Q: no float is converted.
// `dc`: taken off every sample, in 4 n - 30's units (the adapter's DC line; {0, 0}: none).
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

#if defined(__aarch64__)
#include <arm_neon.h>

namespace kp {

// samples: a multiple of 16. r, q: 16-bit floats' bits, `samples` of each.
inline void aic8800_halves(const uint8_t *raw, size_t samples, uint16_t *r, uint16_t *q, float dc_r = 0, float dc_q = 0) {
  // a nibble's value as a 16-bit float's bits, low bytes and high bytes
  uint8_t lo[2][16], hi[2][16];
  for (int n = 0; n < 16; n++) {
    const float v[2] = {static_cast<float>(4 * n - 30) - dc_r, static_cast<float>(4 * n - 30) - dc_q};
    for (int k = 0; k < 2; k++) {
      const __fp16 h = static_cast<__fp16>(v[k]);  // (fcvt: every arm64 core has it)
      uint16_t bits;
      std::memcpy(&bits, &h, 2);
      lo[k][n] = static_cast<uint8_t>(bits), hi[k][n] = static_cast<uint8_t>(bits >> 8);
    }
  }
  // where sample s of a word's four has its nibbles: I in byte 3 (top nibble: 0, low: 2) and byte 2 (1, 3), Q in bytes 1
  // and 0 likewise. Of the two tables given to tbl, the first holds the bytes' top nibbles, the second their low ones.
  uint8_t at_i[16], at_q[16];
  for (int w = 0; w < 4; w++)
    for (int s = 0; s < 4; s++) {
      const int low = s >= 2 ? 16 : 0, odd = s & 1;
      at_i[4 * w + s] = static_cast<uint8_t>(low + 4 * w + (odd ? 2 : 3));
      at_q[4 * w + s] = static_cast<uint8_t>(low + 4 * w + (odd ? 0 : 1));
    }
  const uint8x16_t ai = vld1q_u8(at_i), aq = vld1q_u8(at_q), fifteen = vdupq_n_u8(15);
  const uint8x16_t li = vld1q_u8(lo[0]), hi_i = vld1q_u8(hi[0]), lq = vld1q_u8(lo[1]), hq = vld1q_u8(hi[1]);
  for (size_t i = 0; i < samples; i += 16) {
    const uint8x16_t v = vld1q_u8(raw + i);
    const uint8x16x2_t nib = {{vshrq_n_u8(v, 4), vandq_u8(v, fifteen)}};
    const uint8x16_t ni = vqtbl2q_u8(nib, ai), nq = vqtbl2q_u8(nib, aq);
    const uint8x16x2_t ri = {{vqtbl1q_u8(li, ni), vqtbl1q_u8(hi_i, ni)}}, rq = {{vqtbl1q_u8(lq, nq), vqtbl1q_u8(hq, nq)}};
    vst2q_u8(reinterpret_cast<uint8_t *>(r + i), ri);  // (low byte, high byte, in turn: a little-endian core)
    vst2q_u8(reinterpret_cast<uint8_t *>(q + i), rq);
  }
}

// The same of samples unpacked already (int8 I Q I Q, as a .cs8 file has them): x / 4 as 16-bit floats.
__attribute__((target("arch=armv8.2-a+fp16"))) inline void cs8_halves(const int8_t *iq, size_t samples, uint16_t *r, uint16_t *q) {
  for (size_t i = 0; i < samples; i += 16) {
    const int8x16x2_t v = vld2q_s8(iq + 2 * i);
    vst1q_u16(r + i, vreinterpretq_u16_f16(vcvtq_n_f16_s16(vmovl_s8(vget_low_s8(v.val[0])), 2)));
    vst1q_u16(r + i + 8, vreinterpretq_u16_f16(vcvtq_n_f16_s16(vmovl_high_s8(v.val[0]), 2)));
    vst1q_u16(q + i, vreinterpretq_u16_f16(vcvtq_n_f16_s16(vmovl_s8(vget_low_s8(v.val[1])), 2)));
    vst1q_u16(q + i + 8, vreinterpretq_u16_f16(vcvtq_n_f16_s16(vmovl_high_s8(v.val[1]), 2)));
  }
}

}  // namespace kp
#endif
