// SPDX-License-Identifier: GPL-2.0-only
#include "scan.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "../external/wsdr-studio/third_party/fpvdroid/spectrum.h"

namespace fpv {

void Scanner::start() {
  const std::vector<double> plan = _plan.start();
  _todo.assign(plan.begin(), plan.end());
  _step = 0, _steps = static_cast<int>(plan.size());
  _found.clear();
}

double Scanner::next() {
  if (_todo.empty())
    return 0;
  const double hz = _todo.front();
  _todo.pop_front();
  _step++;
  _settle = kSettleBanks, _restarts = 0;
  _cap.clear();
  return hz;
}

bool Scanner::take(const std::complex<float> *x, size_t n, uint64_t seq, double centre_hz) {
  if (_settle > 0) { // (the chip settling after the retune)
    _settle--;
    _next_seq = seq + 1;
    return false;
  }
  // a gap starts the capture over (its spectrum and the sync check want the samples in a row); not for ever
  if (seq != _next_seq && !_cap.empty() && _restarts++ < 5)
    _cap.clear();
  _next_seq = seq + 1;
  _cap.insert(_cap.end(), x, x + n);
  if (_cap.size() < static_cast<size_t>(kCapture * kFs))
    return false;
  analyse(centre_hz);
  return true;
}

void Scanner::analyse(double centre_hz) {
  kp::Psd psd(1024);
  psd.add(_cap.data(), _cap.size());
  const std::vector<float> db = psd.db();
  const kp::StepSignals s = kp::find_step_signals(db, kFs, kp::ScanPlan::kEdge);
  // extra steps for what this one saw cut: next, before the rest of the plan (in their order)
  const std::vector<double> extra = kp::ScanPlan::hz_of(_plan.step(centre_hz, s.whole, s.cut));
  _todo.insert(_todo.begin(), extra.begin(), extra.end());
  _steps += static_cast<int>(extra.size());
  for (const kp::Hump &h : s.whole) {
    const kp::VideoCheck vc = kp::check_video(_cap.data(), _cap.size(), kFs, h.offset_hz);
    const double mhz = (centre_hz + h.offset_hz) / 1e6;
    std::fprintf(stderr, "scan: %.1f MHz hump %+.2f MHz (%.1f MHz wide, %.1f dB) -> %s %s lock %.2f\n", centre_hz / 1e6,
                 h.offset_hz / 1e6, h.width_hz / 1e6, h.snr_db, vc.video ? "VIDEO" : "no video", vc.std_name, vc.lock);
    if (!vc.video)
      continue;
    // one signal seen from two steps: once, the stronger reading
    auto same = std::find_if(_found.begin(), _found.end(), [&](const Found &f) { return std::abs(f.mhz - mhz) < 4; });
    if (same == _found.end())
      _found.push_back({mhz, h.snr_db, vc.std_name});
    else if (h.snr_db > same->snr_db)
      *same = {mhz, h.snr_db, vc.std_name};
  }
  std::sort(_found.begin(), _found.end(), [](const Found &a, const Found &b) { return a.mhz < b.mhz; });
}

} // namespace fpv
