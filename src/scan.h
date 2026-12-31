// SPDX-License-Identifier: GPL-2.0-only
// The scan: fpvDROID's (native/radio: radio.cpp handle_scan, scan_step_done; scan.h's ScanPlan, vendored), driven by
// one adapter's banks. Step by step through the plan (the common bands, then the low band, and an extra step for a
// signal no step saw whole): retune, let kSettleBanks go by, take kCapture of path A's samples in a row, find the
// signals in their spectrum (find_step_signals) and check each for an analog picture (check_video).
// A card that gives 20 MS/s (the Steam Deck's) sees too little at once for that plan: it goes from channel to channel instead,
// and looks for a carrier at each; what comes of it is the same.
// Plain values in and out (no adapter): the caller retunes and hands it the banks of each retune.
#pragma once
#include <complex>
#include <cstdint>
#include <deque>
#include <string>
#include <vector>

#include "../third_party/fpvdroid-extra/scan.h"

namespace fpv {

class Scanner {
public:
  struct Found {
    double mhz;
    float snr_db;
    float level_db = 0; // of itself, not over the floor (which a strong one lifts)
  };
  static constexpr double kFs = 40e6, kSlowFs = 20e6;
  static constexpr int kSettleBanks = 40;  // ~8 ms after a retune (fpvDROID's Steps; at 20 MS/s 16)
  static constexpr double kCapture = 0.09; // s a step (60 ms acquisition + ~300 lines)

  void start(double fs); // a new scan at so many samples a second (kFs or kSlowFs): its plan, nothing found
  static std::vector<double> channel_plan(); // at kSlowFs: every channel is in the good part of a step, away from its middle
  double next(); // the next step to retune to (Hz); 0: the scan is over
  // A bank of the step's own retune: path A's samples, its number (a gap starts the capture over) and its hardware
  // centre. True once the step is taken and analysed: then next().
  bool take(const std::complex<float> *x, size_t n, uint64_t seq, double centre_hz);

  int step() const { return _step; }   // steps begun
  int steps() const { return _steps; } // with the extra steps given so far
  const std::vector<Found> &found() const { return _found; }

private:
  void analyse(double centre_hz);
  void analyse_channels(double centre_hz, const std::vector<float> &db);
  void check(double centre_hz, double offset_hz, double width_hz, float snr_db); // is it video: then it is found
  void drop_copies();
  struct Look { // a step's spectrum
    double mhz;
    std::vector<float> db;
    float floor; // of the part of it that is good
    float level(double at_mhz, double fs) const; // the mean around there; NAN: not in the good part
  };

  kp::ScanPlan _plan;
  std::deque<double> _todo;
  double _fs = kFs;
  int _step = 0, _steps = 0;
  int _settle = 0, _restarts = 0;
  uint64_t _next_seq = 0;
  std::vector<std::complex<float>> _cap;
  std::vector<Found> _found;
  std::vector<Look> _looks;
};

} // namespace fpv
