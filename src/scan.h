// SPDX-License-Identifier: GPL-2.0-only
// The scan: fpvDROID's (native/radio: radio.cpp handle_scan, scan_step_done; scan.h's ScanPlan, vendored), driven by
// one adapter's banks. Step by step through the plan (the common bands, then the low band, and an extra step for a
// signal no step saw whole): retune, let kSettleBanks go by, take kCapture of path A's samples in a row, find the
// signals in their spectrum (find_step_signals) and check each for an analog picture (check_video).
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
    std::string std; // "PAL", "NTSC"
  };
  static constexpr double kFs = 40e6;
  static constexpr int kSettleBanks = 40;  // ~8 ms after a retune (fpvDROID's Steps)
  static constexpr double kCapture = 0.09; // s a step (60 ms acquisition + ~300 lines)

  void start();  // a new scan: its plan, nothing found
  double next(); // the next step to retune to (Hz); 0: the scan is over
  // A bank of the step's own retune: path A's samples, its number (a gap starts the capture over) and its hardware
  // centre. True once the step is taken and analysed: then next().
  bool take(const std::complex<float> *x, size_t n, uint64_t seq, double centre_hz);

  int step() const { return _step; }   // steps begun
  int steps() const { return _steps; } // with the extra steps given so far
  const std::vector<Found> &found() const { return _found; }

private:
  void analyse(double centre_hz);

  kp::ScanPlan _plan;
  std::deque<double> _todo;
  int _step = 0, _steps = 0;
  int _settle = 0, _restarts = 0;
  uint64_t _next_seq = 0;
  std::vector<std::complex<float>> _cap;
  std::vector<Found> _found;
};

} // namespace fpv
