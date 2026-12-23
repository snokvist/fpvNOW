// SPDX-License-Identifier: GPL-2.0-only
// The sound of an analog video transmitter: an FM carrier 6.5 MHz above the video's, still there in the video
// discriminator's output (kp::Demodulated). Mixed down, filtered and demodulated here; silent where there is no such carrier
// (a transmitter without one, a weak signal), as that would be loud noise.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

namespace fpv {

class FmSound {
public:
  static constexpr int kRate = 50000, kBlock = 500; // samples a second; in a block (10 ms)
  FmSound();
  // The discriminator's output at 20 MS/s; out: each block as it is full (silent: no carrier in it)
  void feed(const float *d, size_t n, const std::function<void(const std::array<int16_t, kBlock> &, bool silent)> &out);
  void skip(size_t n); // samples lost: in their place, silence
private:
  static constexpr int kMix = 80, kMixTaps = 480, kLow = 5, kLowTaps = 50; // 20 MS/s to 250 kS/s to 50 kS/s
  std::vector<float> _mix_i, _mix_q, _low;
  std::vector<float> _in, _fm;
  float _i = 1, _q = 0, _level = 0, _gain = 0; // the carrier's last sample; the de-emphasis; how far it is let through
  double _sum = 0, _sum2 = 0, _count = 0;     // of the carrier's strength, over the last tenth of a second or so
  std::array<int16_t, kBlock> _block{};
  std::array<float, kBlock> _raw{};
  int _fill = 0;
};

} // namespace fpv
