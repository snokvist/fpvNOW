// SPDX-License-Identifier: GPL-2.0-only
// By hand, on a board with an AIC8800D80 that waybeam-sdr's sdr-up.sh has switched: ExpressLRS by it. Receives only. Root; fpvNOW must not have the chip.
//   aic_elrs hops [N]         how evenly it is tuned at 2.4 GHz: N tunes (200), 20 ms apart, between 2411 and 2461 MHz. No radio is needed
//   aic_elrs follow [S] [LOG] [LINK] a radio's packets for S seconds (20), as src/elrs_hopper.h follows it; LOG: each packet; LINK: the one to follow, as the text names it (28d4), none: the one heard most.
//     CHANNELS=FILE: what fpvNOW would fly by (src/elrs_links.h): the system clock (s), the version, "armed" as the packet has it, and the 16 channels (172 .. 1811, at 100 and 333 Hz 0 .. 2046), one line for each time they are handed on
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

#include "../src/aic_tuner.h"
#include "../src/elrs_hopper.h"
#include "../src/elrs_links.h"

using fpv::ElrsHopper;
using fpv::ElrsSlots;
using Rx = wsdr::Aic8800Rx;
constexpr double kFs = ElrsHopper::kFs;

namespace fpv {
double now_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); } // (in fpvnow: src/decode.cpp)
} // namespace fpv
using fpv::now_s;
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
  rx.start({.mhz = ElrsHopper::kHome, .gain = std::getenv("GAIN") ? static_cast<unsigned>(std::atoi(std::getenv("GAIN"))) : 255, .in_place = !std::getenv("AGAIN"), .renew = fpv::kAicRenew}); // (AGAIN=1: each tune by a new start of the recorder; GAIN=0 .. 15: fixed)
  ahead();
  {
    fpv::AicTuner tuner(rx, true);
    Rx::Block b;
    const double t0 = now_s();
    double said = t0, work[3] = {0, 0, 0}, span[3] = {0, 0, 0}, worst = 0, came = t0;
    uint64_t blocks = 0, lost = 0, next = 0;
    if (what == "hops") {
      const int n = static_cast<int>(much);
      for (int asked = 0; now_s() < t0 + 0.02 * n + 1;) {
        if (!rx.next(b))
          continue;
        tuner.block(b);
        if (++blocks > 100 && asked < n && b.sample + Rx::kPacket > next) // (each for a time 15 ms from now)
          next = b.sample + Rx::kPacket + static_cast<uint64_t>(0.02 * kFs), tuner.add({b.sample + Rx::kPacket + static_cast<uint64_t>(0.015 * kFs), asked++ % 2 ? 2461 : 2411});
      }
    } else {
      ElrsHopper h;
      fpv::ElrsLinks links;
      FILE *flown = std::getenv("CHANNELS") ? std::fopen(std::getenv("CHANNELS"), "w") : nullptr;
      if (std::getenv("CHANNELS") && !flown)
        return std::fprintf(stderr, "cannot write %s\n", std::getenv("CHANNELS")), 1;
      const double clock = std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count() - now_s();
      const studio::elrs::Packet *its = nullptr;
      links.wanted = link;
      links.channels_to = [&](const fpv::RcChannels &c) {
        std::fprintf(flown, "%.4f %d %d", clock + its->t_utc, its->ota, (its->bytes[6] & 0x80) != 0);
        for (const int v : c.ch)
          std::fprintf(flown, " %d", v);
        std::fputc('\n', flown);
      };
      std::vector<studio::elrs::Packet> pk;
      std::vector<int8_t> iq(2 * Rx::kPacket);
      uint64_t sticks = 0, tunes = 0, behind = 0;
      double at_once = 1e18;
      int lastn = -1;
      double last = 0, longest = 0;
      ElrsSlots::Counts half;
      while (now_s() < t0 + much) {
        if (!rx.read(b, iq.data()))
          continue;
        const double t = now_s(), c = cpu_s();
        h.scans = t < t0 + much / 2; // (the second half: without the Scanner while packets come)
        const double since = t - static_cast<double>(b.sample + b.samples) / kFs; // (the least of it: a block that came at once)
        at_once = std::min(at_once, since), h.late = since - at_once > 8e-3, behind += h.late; // (as fpvNOW: src/decode.cpp, hop_bank)
        if (h.scans)
          half = h.slots().counts();
        tuner.block(b);
        lost += next && b.sample > next ? b.sample - next : 0, next = b.sample + b.samples, blocks++;
        const size_t state = h.slots().follows() < 0 ? 0 : h.scans ? 1 : 2;
        h.feed(iq.data(), b.samples, b.sample, t, pk, link);
        for (ElrsHopper::Tune to; h.tune(to);)
          tuner.add(to), tunes++;
        work[state] += cpu_s() - c, span[state] += b.samples / kFs, worst = std::max(worst, now_s() - t);
        links.followed = h.slots().follows();
        for (const auto &p : pk) {
          if (flown)
            its = &p, links.add({p}, t, 80);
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
      if (flown)
        std::fclose(flown);
      const auto n = h.slots().counts();
      const auto share = [](uint64_t a, uint64_t b) { return b ? 100. * static_cast<double>(a) / static_cast<double>(b) : 0.; };
      std::printf("packets: %llu of %llu read (%.1f %%); first half %.1f %%, second %.1f %%; %llu of them sticks, the longest time without %.0f ms\n", static_cast<unsigned long long>(n.read), static_cast<unsigned long long>(n.slots), share(n.read, n.slots), share(half.read, half.slots),
                  share(n.read - half.read, n.slots - half.slots), static_cast<unsigned long long>(sticks), 1e3 * longest);
      for (int i = 0; i < 3; i++)
        if (span[i] > 0)
          std::printf("processor while it %s: %.0f %% of a core (%.1f s)\n", i == 0 ? "looks for a link" : i == 1 ? "follows" : "follows without scanning", 100 * work[i] / span[i], span[i]);
      std::printf("%llu of %llu blocks were read more than 8 ms late\n", static_cast<unsigned long long>(behind), static_cast<unsigned long long>(blocks));
      std::printf("a block takes at most %.1f ms (it lasts %.2f); %.1f ms of samples lost in all, tunes and all; the last block came %.2f s before the end\n", 1e3 * worst, 1e3 * Rx::kPacket / kFs, 1e3 * static_cast<double>(lost) / kFs, now_s() - came);
    }
    say("the hole at a tune", tuner.holes), say("its end, later than asked for (earlier: -)", tuner.lates);
    std::printf("%u tunes late or not done, %u not told\n", tuner.missed, tuner.untold);
  }
  const auto s = rx.stop();
  std::printf("in place: %u tunes, %u waited for a frame, %u stretches, the recorder %d to %d from the count at their ends\n", s.placed, s.waited, s.stretches, s.off_min, s.off_max);
  std::printf("the chip: %u packets, %u dropped, %u late, %u tuned, %u refused; the last tune: idle after %.0f us, tuned after %.0f, back after %.0f; end %u\n", s.packets, s.dropped, s.late, s.tuned, s.refused, s.idle_us, s.tuned_us, s.tune_us, s.end);
  if (log)
    std::fclose(log);
  return 0;
} catch (const std::exception &e) {
  return std::fprintf(stderr, "%s\n", e.what()), 1;
}
