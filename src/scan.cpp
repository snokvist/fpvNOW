// SPDX-License-Identifier: GPL-2.0-only
#include "scan.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include <fpvdroid/analog.h>

namespace fpv {

namespace {
// Of a step at 20 MS/s: a channel this far from its middle is looked at there, as a picture is watched (Adapter::for_chip: the chip
// disturbs what is near its own centre; and kp::read_carrier wants 2 MHz free on either side of a carrier, up to 8.5 MHz). On the chip's
// 5 MHz grid every channel has such a step, over it or under it
constexpr double kNearHz = 2.5e6, kFarHz = 5e6;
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
    const double low = mhz.front();
    double hz = std::floor((low * 1e6 + kFarHz) / 5e6) * 5e6;
    while (!in_step(low, hz) && hz > low * 1e6 - kFarHz)
      hz -= 5e6;
    plan.push_back(hz);
    std::erase_if(mhz, [&](double c) { return c == low || in_step(c, hz); });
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

// At 20 MS/s: a carrier at each of the step's channels, where there is one. How strong: 3 MHz either side of its middle, over the step's floor (less, and it would
// depend on how bright the picture is; read_carrier's own figure is the strongest point near by, so a transmitter's edge reads as much as its middle). Of those too near for two
// transmitters the strongest: the others are its edges
void Scanner::analyse_channels(double centre_hz, const std::vector<float> &db) {
  constexpr double kSpanHz = 4e6, kPassHz = 8.5e6, kMiddleHz = 3e6, kApartHz = 7e6;
  const double bin = _fs / static_cast<double>(db.size());
  const auto at = [&](size_t i) { return (static_cast<double>(i) - static_cast<double>(db.size()) / 2) * bin; };
  std::vector<float> band;
  for (size_t i = 0; i < db.size(); i++)
    if (std::abs(at(i)) <= kPassHz)
      band.push_back(db[i]);
  std::nth_element(band.begin(), band.begin() + static_cast<std::ptrdiff_t>(band.size() / 10), band.end());
  const float floor = band[band.size() / 10];
  std::vector<std::pair<float, double>> there; // how strong, where
  for (const kp::FpvChannel &c : kp::fpv_channels()) {
    if (!in_step(c.mhz, centre_hz))
      continue;
    const kp::CarrierReading r = kp::read_carrier(db, _fs, c.mhz * 1e6 - centre_hz, kSpanHz, kPassHz);
    if (!r.centre_hz)
      continue;
    double sum = 0;
    int n = 0;
    for (size_t i = 0; i < db.size(); i++)
      if (std::abs(at(i) - *r.centre_hz) <= kMiddleHz && std::abs(at(i)) > kp::kDcNotchHz && std::abs(at(i)) <= kPassHz)
        sum += std::pow(10., db[i] / 10.), n++;
    if (n > 0)
      there.emplace_back(static_cast<float>(10 * std::log10(sum / n)) - floor, *r.centre_hz);
  }
  std::sort(there.rbegin(), there.rend());
  std::vector<double> taken;
  for (const auto &[snr_db, hz] : there) {
    if (std::any_of(taken.begin(), taken.end(), [&, o = hz](double t) { return std::abs(t - o) < kApartHz; }))
      continue;
    taken.push_back(hz);
    check(centre_hz, hz, 0, snr_db);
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
  // At 20 MS/s a strong one beside a step folds into it, 20 MHz from where it is (MEASURED on an RTL8822CE: 5843 seen at 5820 to 5821 as well, 29 dB
  // weaker). A transmitter that is there itself and so much weaker would be under that one's image anyway
  if (_fs != kFs)
    std::erase_if(_found, [&, all = _found](const Found &f) {
      const bool copy = std::any_of(all.begin(), all.end(), [&](const Found &g) { return std::abs(std::abs(f.mhz - g.mhz) - _fs / 1e6) < 5 && g.snr_db > f.snr_db + 22; });
      if (copy)
        std::fprintf(stderr, "scan: %.1f MHz taken as a stronger VTX folded in\n", f.mhz);
      return copy;
    });
  std::sort(_found.begin(), _found.end(), [](const Found &a, const Found &b) { return a.mhz < b.mhz; });
}

} // namespace fpv
