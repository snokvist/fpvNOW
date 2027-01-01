// SPDX-License-Identifier: GPL-2.0-only
// By hand, on a board with an AIC8800D80 that waybeam-sdr's sdr-up.sh has switched: ExpressLRS by it. Receives only. Root; fpvNOW must not have the chip.
//   aic_elrs hops [N]         how evenly it is tuned at 2.4 GHz: N tunes (200), 20 ms apart, between 2411 and 2461 MHz. No radio is needed
//   aic_elrs follow [S] [LOG] [LINK] a radio's packets for S seconds (20), as src/elrs_hopper.h follows it; LOG: each packet; LINK: the one to follow, as the text names it (28d4), none: the one heard most
#include <pthread.h>
#include <time.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <exception>
#include <mutex>
#include <thread>
#include <vector>

#include "../external/waybeam-sdr/src/aic8800.h"
#include "../src/elrs_hopper.h"

namespace studio {
std::mutex &fftw_plan_mutex() { // (in fpvnow: src/elrs_links.cpp)
  static std::mutex m;
  return m;
}
} // namespace studio

using fpv::ElrsHopper;
using fpv::ElrsSlots;
using Rx = wsdr::Aic8800Rx;
constexpr double kFs = ElrsHopper::kFs;

static double now_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
static double cpu_s() {
  timespec t;
  clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
  return static_cast<double>(t.tv_sec) + 1e-9 * static_cast<double>(t.tv_nsec);
}
static void ahead() { // (ahead of ordinary threads, as fpvNOW's)
  sched_param p{};
  p.sched_priority = 10;
  if (pthread_setschedparam(pthread_self(), SCHED_RR, &p))
    std::fprintf(stderr, "no priority\n");
}

// Tells the chip on a thread of its own, so much ahead of a sample's time that the first block from there begins with it: how much, it learns
class Tuner {
public:
  explicit Tuner(Rx &rx) : _rx(rx), _thread([this] { run(); }) {}
  ~Tuner() {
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
    _off = std::min(_off + 2e-3 * (t - _last), t - static_cast<double>(end) / kFs), _last = t; // (2 ms a second: its sample numbers fall behind by up to 0.5)
    // (a tune that was refused, or overtaken by the next, never shows: what was told before the one that is here is over)
    const auto here = b.tuned != _tuned ? std::find_if(_waits.begin(), _waits.end(), [&](const ElrsHopper::Tune &w) { return w.mhz == static_cast<int>(b.mhz); }) : _waits.end();
    _tuned = b.tuned;
    if (here != _waits.end()) {
      const ElrsHopper::Tune w = *here;
      overtaken += static_cast<unsigned>(here - _waits.begin());
      _waits.erase(_waits.begin(), here + 1);
      if (_end)
        holes.push_back(1e3 * static_cast<double>(b.sample - _end) / kFs);
      if (w.by) {
        const double late = (static_cast<double>(b.sample) - static_cast<double>(w.by)) / kFs;
        lates.push_back(1e3 * late);
        if (std::abs(late) < 5e-3)
          _lead = std::clamp(_lead + 0.1 * late, 1e-3, 0.02);
      }
    } else if (!_waits.empty() && !_telling && t - _told > 0.01) { // (refused, in the middle of somebody's frame: the last one once more)
      refused++, _again = _waits.back().mhz, _waits.clear(), _cv.notify_one();
    }
    _end = end;
  }
  std::vector<double> holes, lates, calls; // ms (after the end, or with no thread about)
  unsigned refused = 0, overtaken = 0;
  double lead() const { return _lead; }

private:
  void run() {
    ahead();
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
        const double at = _todo.front().by ? _off + static_cast<double>(_todo.front().by) / kFs - _lead : 0, wait = at - now_s();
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
      const double a = now_s();
      _rx.hop_now(t.mhz);
      const double took = now_s() - a;
      l.lock();
      _telling = false, _told = now_s();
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

static void say(const char *what, std::vector<double> v) {
  if (v.empty())
    return void(std::printf("%s: none\n", what));
  std::sort(v.begin(), v.end());
  const auto at = [&](double q) { return v[static_cast<size_t>(q * static_cast<double>(v.size() - 1))]; };
  std::printf("%s, ms (%zu): least %.2f, 5 %% %.2f, 25 %% %.2f, middle %.2f, 75 %% %.2f, 95 %% %.2f, most %.2f\n", what, v.size(), v.front(), at(.05), at(.25), at(.5), at(.75), at(.95), v.back());
}

int main(int argc, char **argv) try {
  const std::string what = argc > 1 ? argv[1] : "";
  if (what != "hops" && what != "follow")
    return std::fprintf(stderr, "aic_elrs hops [N] | follow [SECONDS] [LOG] [LINK]\n"), 2;
  const double much = argc > 2 ? std::atof(argv[2]) : what == "hops" ? 200 : 20;
  FILE *log = argc > 3 ? std::fopen(argv[3], "w") : nullptr;
  const int link = argc > 4 ? static_cast<int>(std::strtol(argv[4], nullptr, 16)) : -1;
  Rx rx;
  rx.start({.mhz = ElrsHopper::kHome});
  ahead();
  {
    Tuner tuner(rx);
    Rx::Block b;
    const double t0 = now_s();
    double said = t0, work[3] = {0, 0, 0}, span[3] = {0, 0, 0}, worst = 0, came = t0;
    uint64_t blocks = 0, lost = 0, next = 0;
    if (what == "hops") {
      const int n = static_cast<int>(much);
      for (int asked = 0; now_s() < t0 + 0.02 * n + 1;) {
        if (!rx.next(b))
          continue;
        tuner.block(b, now_s());
        if (++blocks > 100 && asked < n && b.sample + Rx::kPacket > next) // (each for a time 15 ms from now)
          next = b.sample + Rx::kPacket + static_cast<uint64_t>(0.02 * kFs), tuner.add({b.sample + Rx::kPacket + static_cast<uint64_t>(0.015 * kFs), asked++ % 2 ? 2461 : 2411});
      }
    } else {
      ElrsHopper h;
      std::vector<studio::elrs::Packet> pk;
      std::vector<int8_t> iq(2 * Rx::kPacket);
      uint64_t sticks = 0, tunes = 0;
      int lastn = -1;
      double last = 0, longest = 0;
      ElrsSlots::Counts half;
      while (now_s() < t0 + much) {
        if (!rx.read(b, iq.data()))
          continue;
        const double t = now_s(), c = cpu_s();
        h.scans = t < t0 + much / 2; // (the second half: without the Scanner while packets come)
        if (h.scans)
          half = h.slots().counts();
        tuner.block(b, t);
        lost += next && b.sample > next ? b.sample - next : 0, next = b.sample + Rx::kPacket, blocks++;
        const size_t state = h.slots().follows() < 0 ? 0 : h.scans ? 1 : 2;
        h.feed(iq.data(), Rx::kPacket, b.sample, t, pk, link);
        for (ElrsHopper::Tune to; h.tune(to);)
          tuner.add(to), tunes++;
        work[state] += cpu_s() - c, span[state] += Rx::kPacket / kFs, worst = std::max(worst, now_s() - t);
        for (const auto &p : pk) {
          if (p.type == studio::elrs::kSticks && p.nonce >= 0) {
            longest = last > 0 ? std::max(longest, p.t - last) : 0, last = p.t, sticks++, lastn = p.nonce;
          }
          if (log)
            std::fprintf(log, "%.4f %.1f %d %d %04x %d %.1f\n", p.t, p.mhz, p.nonce, p.type, p.seed, p.rate_hz, static_cast<double>(p.db));
        }
        came = t;
        if (t > said + 1) {
          said = t;
          const auto n = h.slots().counts();
          std::printf("%5.1f s: %s %04x, packets %llu of %llu, answers %llu of %llu, %llu tunes, last counter %d\n", t - t0, h.slots().follows() < 0 ? "looks for a link" : "follows", h.slots().follows() & 0xffff, static_cast<unsigned long long>(n.read),
                      static_cast<unsigned long long>(n.slots), static_cast<unsigned long long>(n.answers), static_cast<unsigned long long>(n.asked), static_cast<unsigned long long>(tunes), lastn);
          std::fflush(stdout);
        }
      }
      const auto n = h.slots().counts();
      const auto share = [](uint64_t a, uint64_t b) { return b ? 100. * static_cast<double>(a) / static_cast<double>(b) : 0.; };
      std::printf("packets: %llu of %llu read (%.1f %%); first half %.1f %%, second %.1f %%; %llu of them sticks, the longest time without %.0f ms\n", static_cast<unsigned long long>(n.read), static_cast<unsigned long long>(n.slots), share(n.read, n.slots), share(half.read, half.slots),
                  share(n.read - half.read, n.slots - half.slots), static_cast<unsigned long long>(sticks), 1e3 * longest);
      for (int i = 0; i < 3; i++)
        if (span[i] > 0)
          std::printf("processor while it %s: %.0f %% of a core (%.1f s)\n", i == 0 ? "looks for a link" : i == 1 ? "follows" : "follows without scanning", 100 * work[i] / span[i], span[i]);
      std::printf("a block takes at most %.1f ms (it lasts %.2f); %.1f ms of samples lost in all, tunes and all; the last block came %.2f s before the end\n", 1e3 * worst, 1e3 * Rx::kPacket / kFs, 1e3 * static_cast<double>(lost) / kFs, now_s() - came);
    }
    say("the hole at a tune", tuner.holes), say("its end, later than asked for (earlier: -)", tuner.lates), say("the call", tuner.calls);
    std::printf("asked %.2f ms ahead in the end; %u refused, %u overtaken\n", 1e3 * tuner.lead(), tuner.refused, tuner.overtaken);
  }
  const auto s = rx.stop();
  std::printf("the chip: %u packets, %u dropped, %u late, %u tuned, %u refused; the last tune: idle after %.0f us, tuned after %.0f, back after %.0f; end %u\n", s.packets, s.dropped, s.late, s.tuned, s.refused, s.idle_us, s.tuned_us, s.tune_us, s.end);
  if (log)
    std::fclose(log);
  return 0;
} catch (const std::exception &e) {
  return std::fprintf(stderr, "%s\n", e.what()), 1;
}
