// SPDX-License-Identifier: GPL-2.0-only
// The tunes that ElrsHopper asks for, done by an AIC8800D80 at their sample. For src/aic_card.cpp, and for tests/aic_elrs.cpp, which shows its figures.
#pragma once
#include <cstdint>
#include <deque>
#include <vector>

#include "aic8800.h"
#include "elrs_hopper.h"

namespace fpv {

// Aic8800Config::renew: after so many tunes the chip counts its samples anew. MEASURED at 500 Hz: with 256 the count was up to 210 of them off by then (10 us)
constexpr unsigned kAicRenew = 128;

// The chip itself waits for the sample (Aic8800Rx::hop_at). Here it is seen whether it did: one it refused, or was not told whole, is asked for again, if no
// other is due after it. All on the thread that reads the blocks
template <class Rx> // (a test has a stand-in)
class AicTunerOf {
public:
  explicit AicTunerOf(Rx &rx, bool keep = false) : figures(keep), _rx(rx) {}
  void add(ElrsHopper::Tune t) {
    if (t.by && (t.by > _end + kFar || t.by + kFar < _end)) // (by the numbers of a stream before this one)
      return;
    if (!t.by)
      now(t.mhz);
    else if (_rx.hop_at(t.by, t.mhz))
      _waits.push_back({t.by - kEarly, t.by, t.by + kLate, t.mhz});
    else
      untold++;
  }
  void block(const typename Rx::Block &b) { // each, as it comes
    const uint64_t end = b.sample + b.samples;
    while (!_waits.empty()) {
      const Wait w = _waits.front();
      const bool done = b.sample >= w.from && static_cast<int>(b.mhz) == w.mhz;
      if (!done && end <= w.until)
        break;
      _waits.pop_front();
      if (done) {
        if (figures && _end)
          holes.push_back(1e3 * static_cast<double>(b.sample - _end) / ElrsHopper::kFs);
        if (figures && w.by)
          lates.push_back(1e3 * (static_cast<double>(b.sample) - static_cast<double>(w.by)) / ElrsHopper::kFs);
        break;
      }
      missed++;
      if (_waits.empty())
        now(w.mhz);
    }
    _end = end;
  }
  const bool figures; // kept, for a test:
  std::vector<double> holes, lates; // ms
  unsigned missed = 0, untold = 0;  // not done by the chip; more than wait to be told

private:
  struct Wait {
    uint64_t from, by, until; // samples; by: 0: at once
    int mhz;
  };
  static constexpr uint64_t kEarly = 2000;     // 0.1 ms: it is there some 0.05 before it has to be
  static constexpr uint64_t kLate = 24000;     // 1.2 ms: for somebody's frame it waits up to 1
  static constexpr uint64_t kSoon = 200000;    // 10 ms: what hop_now() takes, with the blocks on their way
  static constexpr uint64_t kFar = 6000000;    // 0.3 s
  void now(int mhz) { _waits.clear(), _rx.hop_now(mhz), _waits.push_back({0, 0, _end + kSoon, mhz}); } // (the chip drops those that wait, too)
  Rx &_rx;
  std::deque<Wait> _waits;
  uint64_t _end = 0;
};
using AicTuner = AicTunerOf<wsdr::Aic8800Rx>;

} // namespace fpv
