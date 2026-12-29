// SPDX-License-Identifier: GPL-2.0-only
// A made link that hops over the whole band, heard by a receiver of 40, 20 or 10 MHz that ElrsWindow moves along (elrs::Scanner::move): how many of
// its packets, and of its receiver's answers, are read; against one that stays where it is.
//   elrs_window_test          the checks      elrs_window_test --more   every rate and width
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <random>
#include <set>

#include "../src/elrs_window.h"
#include "elrs_burst.h"

namespace studio {
std::mutex &fftw_plan_mutex() {
  static std::mutex m;
  return m;
}
} // namespace studio
using namespace studio::elrs;
using cf = std::complex<float>;
static int g_fail = 0;
#define CHECK(c)                                                                                   \
  do {                                                                                             \
    if (!(c))                                                                                      \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c), g_fail++;                           \
  } while (0)

struct Result {
  int sent = 0, read = 0, answers = 0, heard = 0, wrong = 0;
  double from = 0; // s until it followed
  unsigned moves = 0;
};

// noise: a component's deviation at 40 MS/s, a packet's level being 1, and `fades` from the 2nd second on
static Result run(int rate, double fs, bool moves, float noise, double seconds, const char *phrase, int ratio, bool two, float fades = 1) {
  const Mode &m = *mode_for(rate);
  const Uid uid = uid_of_phrase(phrase);
  const uint16_t seed = static_cast<uint16_t>(((uid[4] << 8 | uid[5]) ^ 3) & 0x3FFF);
  const auto order = hop_sequence(uid);
  Result r;
  Scanner sc;
  fpv::ElrsWindow w;
  int step = fpv::ElrsWindow::home(fs);
  double centre = fpv::ElrsWindow::step_mhz(step) * 1e6;
  sc.reset(fs, centre), w.reset(fs, step);
  std::mt19937 rng(7);
  std::normal_distribution<float> g(0, noise * static_cast<float>(std::sqrt(fs / 40e6)));
  std::vector<cf> pool(1 << 20), pool2(two ? 1 << 20 : 0); // (noise, used again from other places)
  for (cf &v : pool)
    v = {g(rng), g(rng)};
  for (cf &v : pool2)
    v = {g(rng), g(rng)};
  const size_t n = 8192;
  const double T = m.slot_us * 1e-6 * (1 + 20e-6), t0 = 0.0123; // (its crystal is 20 ppm slow)
  struct Air { double t; double mhz; std::vector<int> sy; };    // (what is on the air around now)
  std::vector<Air> air;
  std::map<long, std::array<uint8_t, kBytes>> truth;
  std::vector<fpv::ElrsWindow::Move> plan;
  std::vector<Packet> pk;
  std::set<long> got;
  long next = 0;
  std::vector<cf> x(n), z(two ? n : 0);
  double from = 0;
  for (uint64_t at = 0; static_cast<double>(at) / fs < seconds; at += n) {
    const double a = static_cast<double>(at) / fs, b = static_cast<double>(at + n) / fs;
    for (; t0 + static_cast<double>(next) * T - 0.001 < b; next++) {
      const int hop = static_cast<int>(next / m.hop_every), ch = order[static_cast<size_t>(hop % kHopLength)], in = static_cast<int>(next % m.hop_every);
      uint8_t p[kBytes] = {0};
      const bool answer = ratio && next % ratio == 0 && next;
      if (ch == kSyncChannel && in == 1) {
        int code = 0;
        for (int q = ratio; q && q <= 128; q *= 2)
          code++;
        const uint8_t y[7] = {kSync, static_cast<uint8_t>(hop % kHopLength), static_cast<uint8_t>(next), static_cast<uint8_t>(code << 1 | 1), uid[3], uid[4], uid[5]};
        std::copy(y, y + 7, p);
      } else {
        p[0] = answer ? kTelemetry : kSticks, p[1] = answer ? 2 : static_cast<uint8_t>(next);
        for (int i = 2; i < 6; i++)
          p[i] = static_cast<uint8_t>(next * 37 + i * 11);
      }
      set_crc(p, seed);
      Air s;
      symbols_from_bytes(p, m, s.sy);
      s.t = t0 + static_cast<double>(next) * T - (answer ? 0.2e-3 : 0), s.mhz = channel_mhz(ch);
      std::copy(p, p + kBytes, truth[next].begin());
      air.push_back(std::move(s));
    }
    const size_t o = rng() % (pool.size() - n);
    std::copy_n(pool.begin() + static_cast<long>(o), n, x.begin());
    if (two)
      std::copy_n(pool2.begin() + static_cast<long>(o), n, z.begin());
    // the receiver's moves within this bank
    std::vector<std::pair<size_t, double>> centres{{0, centre}};
    while (!plan.empty() && plan.front().t < b) {
      const size_t i = static_cast<size_t>(std::max(0.0, (plan.front().t - a) * fs));
      centre = fpv::ElrsWindow::step_mhz(plan.front().step) * 1e6;
      centres.push_back({i, centre}), sc.move(i, centre), plan.erase(plan.begin());
    }
    for (const Air &s : air)
      for (size_t c = 0; c < centres.size(); c++) {
        const double off = s.mhz * 1e6 - centres[c].second;
        if (std::abs(off) > fs / 2 - 0.4e6)
          continue;
        const size_t i0 = std::max(centres[c].first + (c ? static_cast<size_t>(20e-6 * fs) : 0), static_cast<size_t>(std::max(0.0, (s.t - a) * fs))), i1 = c + 1 < centres.size() ? centres[c + 1].first : n;
        // (the chirps by their phase in closed form: frequency f in a symbol, its phase from the symbol's begin)
        const double Ts = m.symbol_s(), N = 1 << m.sf;
        std::vector<std::pair<double, int>> sy; // begin, value (1000: down)
        static thread_local std::vector<double> dummy;
        double q = 0, ph0 = 0;
        const auto put = [&](int v, bool down, double len) {
          const double s0 = s.t + q, s1 = s0 + len * Ts;
          const auto phase = [&](double u) { // of the chirp from its begin to u
            const double wrap = (N - v) / kBw, k = kBw / Ts;
            const auto part = [&](double t, double f0) { return f0 * t + k * t * t / 2; };
            const double y = u <= wrap ? part(u, -kBw / 2 + v * kBw / N) : part(wrap, -kBw / 2 + v * kBw / N) + part(u - wrap, -kBw / 2);
            return down ? -y : y;
          };
          for (size_t i = std::max(i0, static_cast<size_t>(std::max(0.0, std::ceil((s0 - a) * fs)))); i < i1; i++) {
            const double t = a + static_cast<double>(i) / fs;
            if (t >= s1)
              break;
            const double turns = ph0 + phase(t - s0) + off * (t - s.t);
            const cf v2(static_cast<float>(std::cos(2 * M_PI * turns)), static_cast<float>(std::sin(2 * M_PI * turns)));
            const float lv = s.t > 2 ? fades : 1;
            x[i] += lv * v2;
            if (two)
              z[i] += lv * v2 * cf(0, 0.8f);
          }
          ph0 += phase(len * Ts), q += len * Ts;
        };
        for (int i = 0; i < m.preamble; i++)
          put(0, false, 1);
        put(8, false, 1), put(16, false, 1), put(0, true, 1), put(0, true, 1), put(0, true, 0.25);
        for (int i = 0; i < m.fine_syms; i++)
          put(1, false, 1);
        for (int v : s.sy)
          put(v, false, 1);
      }
    std::erase_if(air, [&](const Air &s) { return s.t + m.burst_s() < b; });
    pk.clear();
    sc.feed(x.data(), n, b, b, pk, two ? z.data() : nullptr);
    if (moves) {
      const bool was = w.follows();
      w.packets(pk, -1, b), w.plan(b + 2e-3, plan); // (orders take 2 ms to the chip)
      if (!was && w.follows())
        from = from ? from : b;
    }
    for (const Packet &p : pk) {
      const long k = std::lround((p.t - t0 + (p.type == kTelemetry ? 0.2e-3 : 0)) / T);
      const auto it = truth.find(k);
      if (it == truth.end() || std::memcmp(it->second.data(), p.bytes, kBytes))
        r.wrong++;
      else
        got.insert(k);
    }
  }
  const double begin = std::max(from, fades < 1 ? 2.1 : 1.0) + 0.2;
  for (const auto &[k, p] : truth) {
    const double t = t0 + static_cast<double>(k) * T;
    if (t < begin || t > seconds - 0.05)
      continue;
    const bool ans = (p[0] & 3) == kTelemetry;
    (ans ? r.answers : r.sent)++, (ans ? r.heard : r.read) += static_cast<int>(got.count(k));
  }
  r.from = from, r.moves = w.moves();
  return r;
}

int main(int argc, char **argv) {
  const bool more = argc > 1 && !std::strcmp(argv[1], "--more");
  const auto say = [](int rate, double fs, bool mv, const Result &r) {
    std::printf("%3d Hz, %2.0f MHz, %s: %4d of %4d packets (%.1f %%), %3d of %3d answers, %d wrong; followed from %.2f s, %u moves\n", rate, fs / 1e6, mv ? "moves" : "stays", r.read, r.sent, 100. * r.read / std::max(r.sent, 1), r.heard, r.answers, r.wrong, r.from, r.moves);
    std::fflush(stdout);
  };
  for (const int rate : more ? std::vector<int>{500, 250, 150, 50} : std::vector<int>{500, 250})
    for (const double fs : more ? std::vector<double>{40e6, 20e6, 10e6} : std::vector<double>{20e6}) {
      const double s = rate == 50 ? 12 : 4;
      const Result still = run(rate, fs, false, 0.3f, s, "test phrase", 8, false), r = run(rate, fs, true, 0.3f, s, "test phrase", 8, false);
      say(rate, fs, false, still), say(rate, fs, true, r);
      CHECK(r.from > 0 && r.wrong == 0 && r.read >= (fs > 30e6 ? 0.98 : fs > 15e6 ? 0.94 : 0.85) * r.sent && r.heard >= 0.8 * r.answers && still.read < 0.6 * still.sent);
    }
  // it fades to some 3 dB over the noise in its channel on each of two antennas: only the slots to come find it then
  for (const double fs : more ? std::vector<double>{40e6, 20e6} : std::vector<double>{20e6}) {
    const Result still = run(250, fs, false, 0.3f, 5, "other bench b", 8, true, 0.08f), r = run(250, fs, true, 0.3f, 5, "other bench b", 8, true, 0.08f);
    std::printf("fades: "), say(250, fs, false, still), std::printf("fades: "), say(250, fs, true, r);
    CHECK(r.read > 0.8 * r.sent && still.read < 0.6 * still.sent);
  }
  std::printf(g_fail ? "%d FAILED\n" : "ok\n", g_fail);
  return g_fail != 0;
}
