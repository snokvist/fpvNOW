// SPDX-License-Identifier: GPL-2.0-only
// The sound of an analog video transmitter: an FM carrier 6.5 MHz above the video's, or 6.0, still there in the video
// discriminator's output (kp::Demodulated). Mixed down, filtered and demodulated here; silent where there is no such carrier
// (a transmitter without one, a weak signal), as that would be loud noise. Where interference or noise breaks the carrier for a
// moment, the sound is drawn straight across, as that would be a loud click. (Both carriers, and that a moment without one
// is to be left out: after fpvDROID's #205, by Piroman1200; written anew.)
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
  void skip(size_t n); // samples lost: bridged where they are few, else silence
  double carrier() const { return kCarriers[_at]; } // where it listens (Hz): with none there, at each by turns
private:
  static constexpr double kCarriers[] = {6.5e6, 6.0e6};
  static constexpr int kMix = 80, kMixTaps = 480, kLow = 5, kLowTaps = 50; // 20 MS/s to 250 kS/s to 50 kS/s
  struct Mix {
    std::vector<float> i, q;
  } _mix[2];
  int _at = 0, _quiet = 0; // the carrier listened at; blocks without one
  std::vector<float> _low;
  void add(float v, bool good); // the next of _fm
  static constexpr size_t kBefore = 3, kAfter = 2, kLongest = 500; // left out beside a broken stretch; the longest one bridged (2 ms)
  float _last = 0, _jump = 0; // the carrier's swing last, and by how much it changes lately
  bool _broken = false; // the end of _fm is: from _from on, _good good ones since
  bool _lost = false;   // ... with samples lost in it, or too long: a line in any case
  size_t _from = 0, _good = 0;
  float _mean = 0; // the carrier's strength lately
  std::vector<float> _in, _fm;
  size_t _drop = 0; // of the next samples, so many go: the steps after a loss lie as before it
  float _i = 0, _q = 0, _level = 0, _gain = 0; // the carrier's last sample; the de-emphasis; how far it is let through
  struct Strength { // the carrier's, over the block
    double sum = 0, sum2 = 0;
    int n = 0;
    void add(double p) { sum += p, sum2 += p * p, n++; }
  } _all, _whole; // (_whole: without the broken ones)
  std::array<int16_t, kBlock> _block{};
  std::array<float, kBlock> _raw{};
  int _fill = 0;
};

} // namespace fpv
