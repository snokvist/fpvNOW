// SPDX-License-Identifier: GPL-2.0-only
#include "scan.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include <fpvdroid/analog.h>

namespace fpv {

namespace {
// Of a step at 20 MS/s: a channel this far from its middle is looked at there, as a picture is watched (Adapter::for_chip: the chip
// disturbs what is near its own centre; the filter ends at 8 to 9 MHz)
constexpr double kNearHz = 2.5e6, kFarHz = 7e6;
bool in_step(double channel_mhz, double centre_hz) {
  const double off = std::abs(channel_mhz * 1e6 - centre_hz);
  return off >= kNearHz && off <= kFarHz;
}
} // namespace

std::vector<double> Scanner::channel_plan() {
  std::vector<double> mhz, plan;
  for (const kp::FpvChannel &c : kp::fpv_channels())
    mhz.push_back(c.mhz);
  std::sort(mhz.begin(), mhz.end());
  while (!mhz.empty()) { // (as far over the lowest one left as it goes: others over it are in the step too)
    const double hz = std::floor((mhz.front() * 1e6 + kFarHz) / 5e6) * 5e6;
    plan.push_back(hz);
    std::erase_if(mhz, [&](double c) { return in_step(c, hz); });
  }
  std::stable_partition(plan.begin(), plan.end(), [](double hz) { return hz > 5635e6; }); // (the common bands first)
  return plan;
}

void Scanner::start(double fs) {
  _fs = fs;
  const std::vector<double> plan = fs == kFs ? _plan.start() : channel_plan();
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
  if (_cap.size() < static_cast<size_t>(kCapture * _fs))
    return false;
  analyse(centre_hz);
  return true;
}

void Scanner::analyse(double centre_hz) {
  kp::Psd psd(1024);
  psd.add(_cap.data(), _cap.size());
  const std::vector<float> db = psd.db();
  if (_fs != kFs)
    return analyse_channels(centre_hz, db);
  const kp::StepSignals s = kp::find_step_signals(db, kFs, kp::ScanPlan::kEdge);
  // extra steps for what this one saw cut: next, before the rest of the plan (in their order)
  const std::vector<double> extra = kp::ScanPlan::hz_of(_plan.step(centre_hz, s.whole, s.cut));
  _todo.insert(_todo.begin(), extra.begin(), extra.end());
  _steps += static_cast<int>(extra.size());
  for (const kp::Hump &h : s.whole)
    check(centre_hz, h.offset_hz, h.width_hz, h.snr_db);
}

// At 20 MS/s: a carrier at each of the step's channels, where there is one
void Scanner::analyse_channels(double centre_hz, const std::vector<float> &db) {
  constexpr double kSpanHz = 4e6, kPassHz = 8.5e6;
  std::vector<double> seen; // (one carrier can be near two channels)
  for (const kp::FpvChannel &c : kp::fpv_channels()) {
    if (!in_step(c.mhz, centre_hz))
      continue;
    const kp::CarrierReading r = kp::read_carrier(db, _fs, c.mhz * 1e6 - centre_hz, kSpanHz, kPassHz);
    if (!r.centre_hz || std::any_of(seen.begin(), seen.end(), [&](double o) { return std::abs(o - *r.centre_hz) < 1e6; }))
      continue;
    seen.push_back(*r.centre_hz);
    check(centre_hz, *r.centre_hz, 0, r.snr_db);
  }
}

void Scanner::check(double centre_hz, double offset_hz, double width_hz, float snr_db) {
  const kp::VideoCheck vc = kp::check_video(_cap.data(), _cap.size(), _fs, offset_hz);
  const double mhz = (centre_hz + offset_hz) / 1e6;
  std::fprintf(stderr, "scan: %.1f MHz hump %+.2f MHz (%.1f MHz wide, %.1f dB) -> %s %s lock %.2f\n", centre_hz / 1e6, offset_hz / 1e6,
               width_hz / 1e6, snr_db, vc.video ? "VIDEO" : "no video", vc.std_name, vc.lock);
  if (!vc.video)
    return;
  // one signal seen from two steps: once, the stronger reading
  auto same = std::find_if(_found.begin(), _found.end(), [&](const Found &f) { return std::abs(f.mhz - mhz) < 4; });
  if (same == _found.end())
    _found.push_back({mhz, snr_db});
  else if (snr_db > same->snr_db)
    *same = {mhz, snr_db};
  std::sort(_found.begin(), _found.end(), [](const Found &a, const Found &b) { return a.mhz < b.mhz; });
}

} // namespace fpv
