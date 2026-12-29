// SPDX-License-Identifier: GPL-2.0-only
// By hand, not in the build: the whole ELRS band folded into 5 MS/s (channel 80 MHz wide, the chip only selects samples), no hopping. Receives only.
// An 8812CU needs set_cap(4) (below) or hangs until it is unplugged. MEASURED on an 8812BU: docs/measurements.md
#include <atomic>
#include <cmath>
#include <cstdio>
#include <memory>
#include <mutex>
#include <thread>
#include <condition_variable>
#include <deque>
#include <time.h>
#include "receiver.h"
#include "session.h"
#include "stream88xx.h"
#include "stream_cu.h"
#include "elrs.h"
namespace studio { std::mutex &fftw_plan_mutex() { static std::mutex m; return m; } }
using namespace wsdr;
static double now(){ timespec t; clock_gettime(CLOCK_REALTIME,&t); return t.tv_sec+t.tv_nsec*1e-9; }
int main(int c, char **v) {
  if (c < 8) return 2;
  const int width = atoi(v[3]), centre = atoi(v[4]); const double secs = atof(v[5]), gain = atof(v[6]);
  try {
    Session s(std::make_shared<Logger>());
    OpenOpts o; const bool bu = c > 8 && std::string(v[8]) == "bu"; o.pid = bu ? 0xb812 : 0xc812; o.bus = atoi(v[1]); o.port = v[2]; o.thermal_track = false; o.bw = width;
    // primary and offset for the centre, as Receiver::primary_for
    if (width == 20) o.channel = centre, o.offset = 0;
    else if (width == 40) o.channel = centre - 2, o.offset = 1;
    else o.channel = centre >= 7 ? centre - 6 : centre >= 3 ? centre - 2 : centre + 2, o.offset = centre >= 7 ? 1 : centre >= 3 ? 2 : 3;
    s.open(o);
    if (!bu) s.reg().set_cap(4); // the 8822C hangs on larger ones
    StreamCfg k; k.la.rate_sel = 4; k.la.dma_type = 4; k.la.no_cca = true; k.la.igi = Receiver::igi_for(gain, !bu); k.guard_us = 20; k.depth = bu ? 64 : 256; if (bu) k.la.dfir = width;
    studio::elrs::Scanner sc; const double fs = 5e6, f0 = 2407e6 + centre * 5e6; sc.reset(fs, f0 + 0.5e6);
    FILE *f = fopen(v[7], "w"); std::mutex m; std::condition_variable cv; std::deque<std::pair<double,std::vector<uint64_t>>> q; bool end = false; double rms = 0; long nb = 0;
    std::thread dec([&] { std::vector<std::complex<float>> a(8192), b(8192); std::vector<studio::elrs::Packet> pk; double ph = 0;
      for (;;) { std::pair<double,std::vector<uint64_t>> j; { std::unique_lock<std::mutex> l(m); cv.wait(l, [&] { return end || !q.empty(); }); if (q.empty()) return; j = std::move(q.front()); q.pop_front(); }
        double e = 0;
        for (size_t i = 0; i < 8192; i++) { const uint64_t w = j.second[i]; const std::complex<float> r(cosf(ph), sinf(ph)); ph -= 2 * M_PI * 0.5e6 / fs; if (ph < -M_PI) ph += 2 * M_PI;
          a[i] = std::complex<float>(la_i(w), la_q(w)); e += std::norm(a[i]); a[i] *= r; b[i] = std::complex<float>(path_b_i(w), path_b_q(w)) * r; }
        rms += e / 8192; nb++;
        pk.clear(); sc.feed(a.data(), 8192, j.first, j.first, pk, b.data());
        for (auto &p : pk) { fprintf(f, "%.6f %.1f %d %04x %d %.1f ", p.t_utc, p.mhz, p.rate_hz, p.seed, p.type, (double)p.db); for (int i = 0; i < 8; i++) fprintf(f, "%02x", p.bytes[i]); fprintf(f, "\n"); } } });
    double start = 1e300, begun = 0; constexpr double B = 8192 / 5e6; long stale = 0;
    const std::function<bool(const uint8_t *, const BankInfo &)> on = [&](const uint8_t *b, const BankInfo &bi) { start = std::min(start + B * 50e-6, now() - (bi.seq + 1.) * B - bi.end_us * 1e-6); stale += bi.stale;
      std::vector<uint64_t> w(8192); memcpy(w.data(), b, 65536); { std::lock_guard<std::mutex> l(m); q.push_back({start + (bi.seq + 1.) * B, std::move(w)}); } cv.notify_one(); return now() - begun < secs; };
    begun = now(); const StreamStats r = bu ? Stream8822b(s, k).run(on) : Stream8822c(s, k).run(on);
    { std::lock_guard<std::mutex> l(m); end = true; } cv.notify_one(); dec.join(); fclose(f);
    printf("width %d centre %.0f MHz: %llu banks, %ld stale, ship %.0f us, rms %.1f, %s\n", width, f0/1e6, (unsigned long long)r.banks, stale, r.end_max_us, std::sqrt(rms / std::max(nb, 1L)), r.error.empty() ? "no error" : r.error.c_str());
  } catch (const std::exception &e) { return fprintf(stderr, "%s\n", e.what()), 1; }
}
