// SPDX-License-Identifier: GPL-2.0-only
// The tunes that ElrsHopper asks for, done by an AIC8800D80 in time. For src/aic_card.cpp, and for tests/aic_elrs.cpp, which shows its figures.
#pragma once
#include <pthread.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

#include "aic8800.h"
#include "elrs_hopper.h"

namespace fpv {

// Tells the chip on a thread of its own, so much ahead of a sample's time that the first block from there begins with it: how much, it learns
class AicTuner {
public:
  using Rx = wsdr::Aic8800Rx;
  explicit AicTuner(Rx &rx, bool keep = false) : figures(keep), _rx(rx), _thread([this] { run(); }) {}
  ~AicTuner() {
    {
      const std::lock_guard l(_m);
      _stop = true;
    }
    _cv.notify_one(), _thread.join();
  }
  void add(ElrsHopper::Tune t) {
    const std::lock_guard l(_m);
    _todo.push_back(t), _cv.notify_one();
  }
  void block(const Rx::Block &b, double t) { // each, as it comes
    const std::lock_guard l(_m);
    const uint64_t end = b.sample + Rx::kPacket;
    _off = std::min(_off + 2e-3 * (t - _last), t - static_cast<double>(end) / ElrsHopper::kFs), _last = t; // (2 ms a second: its sample numbers fall behind by up to 0.5)
    // (a tune that was refused, or overtaken by the next, never shows: what was told before the one that is here is over)
    const auto here = b.tuned != _tuned ? std::find_if(_waits.begin(), _waits.end(), [&](const ElrsHopper::Tune &w) { return w.mhz == static_cast<int>(b.mhz); }) : _waits.end();
    _tuned = b.tuned;
    if (here != _waits.end()) {
      const ElrsHopper::Tune w = *here;
      overtaken += static_cast<unsigned>(here - _waits.begin());
      _waits.erase(_waits.begin(), here + 1);
      if (_end && figures)
        holes.push_back(1e3 * static_cast<double>(b.sample - _end) / ElrsHopper::kFs);
      if (w.by) {
        const double late = (static_cast<double>(b.sample) - static_cast<double>(w.by)) / ElrsHopper::kFs;
        if (figures)
          lates.push_back(1e3 * late);
        if (std::abs(late) < 5e-3)
          _lead = std::clamp(_lead + 0.1 * late, 1e-3, 0.02);
      }
    } else if (!_waits.empty() && !_telling && t - _told > 0.01) { // (refused, in the middle of somebody's frame: the last one once more. At 500 Hz the next tune comes before that)
      refused++, _again = _waits.back().mhz, _waits.clear(), _cv.notify_one();
    }
    _end = end;
  }
  const bool figures; // kept, for a test:
  std::vector<double> holes, lates, calls; // ms (after the end, or with no thread about)
  unsigned refused = 0, overtaken = 0;
  double lead() const { return _lead; }

private:
  static double steady() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); } // (block()'s clock)
  static void raise() { // (ahead of the decoders: it sleeps nearly always)
    sched_param p{};
    p.sched_priority = 10;
    pthread_setschedparam(pthread_self(), SCHED_RR, &p);
  }
  void run() {
    raise();
    std::unique_lock l(_m);
    for (;;) {
      if (_stop)
        return;
      if ((_todo.empty() && !_again) || _off > 1e17) {
        _cv.wait_for(l, std::chrono::milliseconds(20));
        continue;
      }
      ElrsHopper::Tune t{0, _again};
      if (!_todo.empty()) {
        const double at = _todo.front().by ? _off + static_cast<double>(_todo.front().by) / ElrsHopper::kFs - _lead : 0, wait = at - steady();
        if (wait > 1) { // (by the numbers of a stream before this one)
          _todo.pop_front();
          continue;
        }
        if (wait > (_again ? 5e-3 : 50e-6)) { // (time for the other first?)
          if (!_again) {
            _cv.wait_for(l, std::chrono::duration<double>(wait));
            continue;
          }
        } else
          t = _todo.front(), _todo.pop_front();
      }
      _again = 0, _waits.push_back(t), _telling = true;
      l.unlock();
      const double a = steady();
      _rx.hop_now(t.mhz);
      const double took = steady() - a;
      l.lock();
      _telling = false, _told = steady();
      if (figures)
        calls.push_back(1e3 * took);
    }
  }
  Rx &_rx;
  std::mutex _m;
  std::condition_variable _cv;
  bool _stop = false, _telling = false;
  int _again = 0; // MHz
  uint32_t _tuned = 0;
  std::deque<ElrsHopper::Tune> _todo, _waits;
  double _off = 1e18, _last = 0, _lead = 4e-3, _told = 0;
  uint64_t _end = 0;
  std::thread _thread;
};

} // namespace fpv
