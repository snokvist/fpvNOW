// SPDX-License-Identifier: GPL-2.0-only
// radxa_live: analog video on the board's own screen. The built-in AIC8800D80 receives (waybeam-sdr's Aic8800Rx), fpvDROID's decoder
// decodes with fpvNOW's picture switches, the display chip scales (screen.h). ../README.md.
//
//   radxa_live MHZ [options]       after aic8800/tools/sdr-up.sh, as root, with no other program on the screen
//   --seconds S     then end (default: until Ctrl+C)
//   --gain N        fixed, 0..15 (default: the chip's own AGC)
//   --aspect W:H    the camera's picture (default 4:3)
//   --hz N          the screen's rate nearest to N (default: its highest)
//   --shot F        the last picture on the screen into F, a .ppm
//   --play F.cs8    a recording in place of the receiver, in real time, over and over
//
// Three threads, ahead of every ordinary one (SCHED_FIFO 1; without that one picture in ten came 10 ms late or more): this one takes the chip's packets and runs demod(), the second the sync and the line grid, the third (the
// decoder's own, DecoderOpts::draw_thread) draws, and copies each strip into the screen's buffer as it is done, so that at a
// picture's end there is nothing left to do but to show it. Every two seconds a line on standard output says how it goes.
#include <pthread.h>
#include <signal.h>
#include <sys/prctl.h>
#include <time.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "../../src/aic8800_halves.h"
#include "aic8800.h"
#include "screen.h"
#include "video.h"

namespace {
std::atomic<bool> g_end{false};
constexpr double kRate = 20e6;

double now(clockid_t c = CLOCK_MONOTONIC) {
  timespec t;
  clock_gettime(c, &t);
  return static_cast<double>(t.tv_sec) + 1e-9 * static_cast<double>(t.tv_nsec);
}
double cpu() { return now(CLOCK_THREAD_CPUTIME_ID); }

float part(std::vector<float> &v, double of) { // sorts v
  if (v.empty()) return 0;
  std::sort(v.begin(), v.end());
  return v[std::min(v.size() - 1, static_cast<size_t>(of * static_cast<double>(v.size())))];
}

void name(const char *is) {
  prctl(PR_SET_NAME, is);
  const sched_param one{.sched_priority = 1};
  if (pthread_setschedparam(pthread_self(), SCHED_FIFO, &one)) std::fprintf(stderr, "%s: no real-time priority\n", is);
}

// When a sample was taken, from when its packet was read: the packet that came the soonest after its samples says how the two
// clocks stand. It is forgotten at 50 us a second, for the clocks do not run alike.
struct SampleClock {
  double off = 1e18, last = 0;
  double at(uint64_t end, double t) {
    off = std::min(off + 50e-6 * (t - last), t - static_cast<double>(end) / kRate);
    last = t;
    return off + static_cast<double>(end) / kRate;
  }
};
} // namespace

int main(int argc, char **argv) {
  double mhz = 0, seconds = 1e9, aspect = 4.0 / 3, hz = 0;
  unsigned gain = 255;
  const char *shot = nullptr, *play = nullptr;
  for (int i = 1; i < argc; i++) {
    const std::string a = argv[i];
    const auto val = [&] { return i + 1 < argc ? argv[++i] : (std::fprintf(stderr, "%s wants a value\n", a.c_str()), std::exit(2), ""); };
    if (a == "--seconds") seconds = std::atof(val());
    else if (a == "--gain") gain = static_cast<unsigned>(std::atoi(val()));
    else if (a == "--hz") hz = std::atof(val());
    else if (a == "--shot") shot = val();
    else if (a == "--play") play = val();
    else if (a == "--aspect") {
      double w = 0, h = 0;
      if (std::sscanf(val(), "%lf:%lf", &w, &h) != 2 || w <= 0 || h <= 0) return std::fprintf(stderr, "--aspect 4:3 or 16:9\n"), 2;
      aspect = w / h;
    } else if (a[0] == '-') return std::fprintf(stderr, "what is %s? (live.cpp)\n", a.c_str()), 2;
    else mhz = std::atof(argv[i]);
  }
  if (!play && mhz <= 0) return std::fprintf(stderr, "radxa_live MHZ [options]: see live.cpp\n"), 2;
  signal(SIGINT, [](int) { g_end = true; });
  signal(SIGTERM, [](int) { g_end = true; });

  try {
    std::vector<int8_t> rec;
    if (play) {
      std::ifstream f(play, std::ios::binary);
      rec.assign(std::istreambuf_iterator<char>(f), {});
      if (rec.size() < 2 * wsdr::Aic8800Rx::kPacket) return std::fprintf(stderr, "%s: no recording\n", play), 1;
    }
    Screen screen;

    // The drawing's thread: strips into the screen's buffer, and the whole picture to the screen
    int height = 576;
    double picture_first = 0;
    std::atomic<double> draw_cpu{0}, copy_cpu{0};
    screen.set(720, height, aspect, hz); // now: it takes some 0.2 s, in which samples would be lost
    std::printf("screen: %s\n", screen.mode().c_str());
    bool named = false;
    const auto sink = [&](const kp::Frame &f) {
      if (!named) name("draw"), named = true;
      const double c0 = cpu();
      if (f.height != height) { // the other standard
        if (f.y0) return;       // (from a picture's top)
        screen.set(f.width, height = f.height, aspect, hz);
      }
      if (f.y0 == 0) picture_first = f.times.t_first;
      const size_t row = static_cast<size_t>(f.width) * 4, to = screen.stride();
      uint8_t *back = screen.back();
      for (int y = f.y0; y < f.y1; y++) std::memcpy(back + static_cast<size_t>(y) * to, f.data + static_cast<size_t>(y) * row, row);
      if (f.finished() && picture_first > 0 && f.times.t_last > 0) screen.show(picture_first, f.times.t_last);
      const double c1 = cpu();
      copy_cpu = copy_cpu + (c1 - c0), draw_cpu = c1;
    };
    kp::DecoderOpts d{};
    d.full_scale = 32; // aic8800_halves.h
    d.draw_thread = true;
    const kp::PictureOpts p{.comb = true, .smooth_lines = true, .strips = true, .hold_frames = 2, .auto_levels = false,
                            .noise_filter = true, .follow_carrier = true};
    kp::FrontEnd fe(kRate, 0, sink, d, p);
    if (!fe.takes_halves()) return std::fprintf(stderr, "this processor has no 16-bit floats\n"), 1;

    // demod() ahead of decode() by a few blocks, which go round
    constexpr size_t kQueue = 16;
    kp::Demodulated q[kQueue];
    std::mutex m;
    std::condition_variable cv;
    size_t made = 0, taken = 0;
    bool done = false;
    double decode_cpu = 0;
    kp::DecoderStats stats; // (m) as decode()'s thread last had them
    std::string trouble;
    std::thread decoder([&] {
      name("decode");
      for (;;) {
        {
          std::unique_lock<std::mutex> l(m);
          cv.wait(l, [&] { return taken < made || done; });
          if (taken == made) return;
        }
        fe.decode(q[taken % kQueue]);
        const kp::DecoderStats s = taken % 64 ? kp::DecoderStats{} : fe.stats();
        {
          std::lock_guard<std::mutex> l(m);
          if (taken % 64 == 0) stats = s;
          taken++, decode_cpu = cpu();
        }
        cv.notify_all();
      }
    });
    const auto end_decoder = [&] {
      {
        std::lock_guard<std::mutex> l(m);
        done = true;
      }
      cv.notify_all();
      decoder.join();
    };

    wsdr::Aic8800Rx rx;
    try {
      if (!play) rx.start({.mhz = mhz, .gain = gain});
      name("demod");
      constexpr size_t n = wsdr::Aic8800Rx::kPacket;
      kp::IqBlock x;
      SampleClock clock;
      uint64_t expect = 0, lost = 0, packets = 0, played = 0;
      size_t fullest = 0;
      double behind = 0; // the most a packet's samples waited for demod()
      bool first = true;
      const double t0 = now();
      double said = t0, c0 = cpu(), dec0 = 0, draw0 = 0, copy0 = 0;
      uint8_t agc = 0;
      std::vector<float> ages; // of every picture's last line at its refresh, from the third second on
      while (!g_end && now() - t0 < seconds) {
        kp::StreamCut cut;
        double t_end = 0;
        x.as_halves(n);
        if (play) {
          const size_t whole = rec.size() / (2 * n);
          kp::cs8_halves(rec.data() + 2 * n * (played % whole), n, x.r.data(), x.i.data());
          t_end = t0 + static_cast<double>(++played * n) / kRate;
          const double wait = t_end - now();
          if (wait > 0) {
            const timespec t{0, static_cast<long>(wait * 1e9)};
            nanosleep(&t, nullptr);
          }
        } else {
          wsdr::Aic8800Rx::Block b;
          const uint8_t *raw = rx.next(b);
          if (!raw) {
            if (now() - t0 > 2 && !packets) throw std::runtime_error("the chip sends nothing");
            continue;
          }
          t_end = clock.at(b.sample + n, now());
          if (!first && b.sample > expect) cut.lost = b.sample - expect, lost += cut.lost;
          expect = b.sample + n, first = false, agc = b.agc;
          kp::aic8800_halves(raw, n, x.r.data(), x.i.data());
        }
        packets++;
        behind = std::max(behind, now() - t_end);
        {
          std::unique_lock<std::mutex> l(m);
          cv.wait(l, [&] { return made - taken < kQueue; });
          fullest = std::max(fullest, made - taken);
        }
        kp::Demodulated &out = q[made % kQueue];
        fe.demod(x, out, cut);
        out.t_end = t_end;
        {
          std::lock_guard<std::mutex> l(m);
          made++;
        }
        cv.notify_all();

        const double t = now();
        if (t - said < 2) continue;
        kp::DecoderStats s;
        double dec;
        {
          std::lock_guard<std::mutex> l(m);
          s = stats, dec = decode_cpu;
        }
        const double k = 1000 / (t - said), c = cpu(), dr = draw_cpu, co = copy_cpu;
        Screen::Shown sh = screen.shown();
        if (said > t0) ages.insert(ages.end(), sh.newest_ms.begin(), sh.newest_ms.end());
        std::printf("%5.1f s: %s lock %3.0f %%, sync snr %.0f, filter %.1f MHz, agc %u; %.1f pictures/s shown, %llu replaced, last line %.1f ms old at the "
                    "refresh (99 %%: %.1f), first %.1f; demod %.0f decode %.0f draw %.0f (copy %.0f) ms/s; lost %llu, waited %.1f ms, queue %zu\n",
                    t - t0, s.acquiring ? "looking" : s.std_name, 100 * s.lock_recent, s.sync_snr, s.filter_mhz, agc, static_cast<double>(sh.pictures) * k / 1000,
                    static_cast<unsigned long long>(sh.replaced), part(sh.newest_ms, 0.5), part(sh.newest_ms, 0.99), part(sh.oldest_ms, 0.5), (c - c0) * k,
                    (dec - dec0) * k, (dr - draw0) * k, (co - copy0) * k, static_cast<unsigned long long>(lost), behind * 1e3, fullest);
        std::fflush(stdout);
        said = t, c0 = c, dec0 = dec, draw0 = dr, copy0 = co, fullest = 0, behind = 0;
      }
      const size_t all = ages.size();
      const auto over = [&](float ms) { return std::count_if(ages.begin(), ages.end(), [&](float a) { return a > ms; }); };
      if (all) {
        const long o20 = over(20), o30 = over(30), o50 = over(50);
        std::printf("all: %zu pictures, last line %.1f ms old at the refresh in the middle, 99 %%: %.1f, 99.9 %%: %.1f, oldest %.1f; over 20 ms %ld, over 30 %ld, "
                    "over 50 %ld; lost %llu samples\n", all, part(ages, 0.5), part(ages, 0.99), part(ages, 0.999), ages.back(), o20, o30, o50,
                    static_cast<unsigned long long>(lost));
      }
    } catch (const std::exception &e) {
      trouble = e.what();
    }
    if (!play && trouble.empty()) {
      const wsdr::Aic8800Rx::Stats s = rx.stop();
      std::printf("chip: %u packets, %u dropped, %u late, end %u\n", s.packets, s.dropped, s.late, s.end);
    }
    end_decoder();
    if (shot && height && !screen.shot(shot)) std::fprintf(stderr, "%s: not written\n", shot);
    if (!trouble.empty()) return std::fprintf(stderr, "%s\n", trouble.c_str()), 1;
  } catch (const std::exception &e) {
    return std::fprintf(stderr, "%s\n", e.what()), 1;
  }
  return 0;
}
