// SPDX-License-Identifier: GPL-2.0-only
#include "elrs_slots.h"

#include <fftw3.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <mutex>
#include <utility>

#include "../third_party/wsdr-studio/dsp.h" // (fftw_plan_mutex)

namespace fpv {
using namespace studio::elrs;
using cf = std::complex<float>;

namespace {
constexpr double kPi = 3.14159265358979323846;
constexpr double kChip = kFoldFs / kBw; // samples a chip: 80 / 13
constexpr size_t kRing = 1 << 18;       // 52 ms: more than four of the longest packets
constexpr int kTaps = 48, kPhases = 64; // the filter to one sample a chip: 8 chips long
constexpr int kWobble = 12;             // chips: a real radio's packets come so much early or late at most (MEASURED: two groups 9 us apart, 97 % within 12 us)
constexpr int kDue = 40 + 75;           // samples after a packet's end that it needs, and some: the wobble with it
constexpr float kOver = 8;              // an emitter: so many times the link's own power
constexpr double kFade = 2;             // s: a link's count halves, so that one that is gone soon weighs less than one that came
constexpr double kQuiet = 1;            // s without a packet: its clock is not trusted any more
constexpr double kForget = 120;         // s: nor its place in the hop order (20 ppm: 2.4 ms by then, but the clock was measured)

typedef float v4 __attribute__((vector_size(16), aligned(4), may_alias)); // (wider ones are slow where the processor has none)
inline float sum(const v4 &v) { // (by reference: by value, less aligned than its size, it stops g++ for arm64)
  return v[0] + v[1] + v[2] + v[3];
}

// Raised cosine, flat to 0.4 of the chips' rate, half at 0.5: at one sample a chip what folds over the edge there adds up to the chirp again
struct Kernel {
  float h[kPhases + 1][kTaps]; // for a time p / kPhases of a sample after sample kTaps / 2 - 1
  Kernel() {
    constexpr double r = 0.25;
    for (int p = 0; p <= kPhases; p++) {
      double all = 0;
      for (int k = 0; k < kTaps; k++) {
        const double t = (k - (kTaps / 2 - 1) - static_cast<double>(p) / kPhases) / kChip, d = 1 - 4 * r * r * t * t;
        const double sinc = std::abs(t) < 1e-9 ? 1 : std::sin(kPi * t) / (kPi * t), cosine = std::abs(d) < 1e-6 ? kPi / 4 : std::cos(kPi * r * t) / d;
        const double u = t * kChip / (kTaps / 2.0), w = std::abs(u) < 1 ? std::cos(kPi * u / 2) * std::cos(kPi * u / 2) : 0;
        h[p][k] = static_cast<float>(sinc * cosine * (0.5 + 0.5 * w)), all += h[p][k];
      }
      for (float &v : h[p])
        v = static_cast<float>(v / all);
    }
  }
};
const Kernel &kernel() {
  static const Kernel k;
  return k;
}

const uint8_t *codewords() { // LoRa's Hamming(8,4), [value], its first bit on top
  static const auto w = [] {
    std::array<uint8_t, 16> c{};
    for (int i = 0; i < 16; i++) {
      const int a = i & 1, b = i >> 1 & 1, d = i >> 2 & 1, e = i >> 3 & 1;
      c[static_cast<size_t>(i)] = static_cast<uint8_t>(a << 7 | b << 6 | d << 5 | e << 4 | (a ^ b ^ d) << 3 | (b ^ d ^ e) << 2 | (a ^ b ^ e) << 1 | (a ^ d ^ e));
    }
    return c;
  }();
  return w.data();
}
constexpr uint8_t kWhiten[kFullBytes] = {0xFF, 0xFE, 0xFC, 0xF8, 0xF0, 0xE1, 0xC2, 0x85, 0x0B, 0x17, 0x2F, 0x5E, 0xBC};

} // namespace

struct ElrsSlots::Impl {
  enum class State {
    Waits,   // for a sync packet
    Learns,  // which of the 128 orders (ExpressLRS 4: of 32768)
    Follows, // reads each slot
    Checks   // it was lost, or the samples began anew: are the Scanner's packets where its clock and its order say?
  } state = State::Waits;

  using Order = std::array<uint8_t, kHopLength>;
  // Time counts in samples of 5 MS/s everywhere; the rings have `wide` to each (1: folded)
  size_t wide = 1;
  double centre = 0;
  bool two = true; // antennas
  std::vector<cf> ring_a = std::vector<cf>(kRing), ring_b = std::vector<cf>(kRing);
  std::vector<uint32_t> words_a, words_b; // (80 or 20 MS/s: I and Q, 12 bits each, in place of the two)
  uint64_t fed = 0;
  double t_end = 0, utc_end = 0;

  int link = -1;
  uint64_t yours = 0; // (ElrsSlots::yours)
  std::array<int, 1 << 14> count{}; // of each link's packets, fading (to follow the one heard most)

  // The link: slot 0 (moved along with each packet) begins at `at`
  const Mode *m = nullptr;
  int ota = 3; // its version, 3 or 4
  Uid uid{};   // (bytes 4 and 5, and of ExpressLRS 3 byte 3: what a sync packet says of it)
  bool mirror = false;
  double cfo = 0;                // Hz
  double at = 0, period = 0;     // samples, from the first one fed
  double utc = 0;                // `at` on the computer's clock, over a reset
  int nonce = 0, index = 0, ratio = 0;
  bool counted = false;          // `nonce` is as a sync packet said it, and the samples went on since: else packets come out without a counter (Packet::nonce)
  double heard = 0;              // the last packet (samples)
  float level = 0, floor_ = 0;   // its power a chip, and the noise's there, both antennas
  std::array<uint8_t, 128> given{}; // of the slots before: their packets went out (by packet counter)
  std::array<double, 128> given_at{};
  Counts counts;

  std::vector<Order> orders; // (Follows, Checks: the one)
  std::vector<int> score;
  // ExpressLRS 4, whose sync packet leaves 15 bits of the order's seed open: the orders are made over half a second of samples, once kFirst hops were
  // heard, and only those are kept that fit 7 in 10 of the hops so far, as the vote asks (of five all but one: some 200 of them, at most about 1000)
  static constexpr int kOrders4 = 1 << 15;
  static constexpr size_t kFirst = 5;
  int made = kOrders4;                        // of them, so far
  std::vector<std::pair<long, double>> first; // the hops heard until all are made: which, and where (MHz)
  uint64_t made_from = 0;                     // `fed` when the fifth was heard
  long voted = 0;
  int votes = 0, right = 0, wrong = 0;

  // The chirps and the FFT of the link's rate
  int n = 0; // chips a symbol
  fftwf_plan plan = nullptr;
  fftwf_complex *buf = nullptr;
  std::vector<cf> down;                        // a down-chirp
  std::vector<cf> mixed_a, mixed_b, chips_a, chips_b;
  std::vector<float> energy;                   // [value], of the symbol in hand
  std::vector<cf> bins_a, bins_b;              // [symbol][value]: the payload's
  std::vector<int> syms;

  Impl() {
    const uint8_t none[kFullBytes] = {0};
    uint8_t some[kBytes];
    from_full(none, some), seed_of(some), kernel(); // (their tables take some 0.1 s the first time: not while packets come in)
  }
  ~Impl() { free_plan(); }
  void free_plan() {
    std::lock_guard<std::mutex> l(studio::fftw_plan_mutex());
    if (plan)
      fftwf_destroy_plan(plan), fftwf_free(buf);
    plan = nullptr, buf = nullptr;
  }

  void rate(const Mode &mode) {
    if (m == &mode)
      return;
    m = &mode, n = 1 << mode.sf;
    demod = std::make_unique<Demod>(mode, kFoldFs);
    free_plan();
    {
      std::lock_guard<std::mutex> l(studio::fftw_plan_mutex());
      buf = fftwf_alloc_complex(static_cast<size_t>(n));
      plan = fftwf_plan_dft_1d(n, buf, buf, FFTW_FORWARD, FFTW_ESTIMATE);
    }
    down.resize(static_cast<size_t>(n)), energy.resize(static_cast<size_t>(n));
    for (int c = 0; c < n; c++) { // (up from -BW / 2: phase c^2 / 2n - c / 2 turns)
      const double turns = static_cast<double>(c) * c / (2.0 * n) - c / 2.0;
      down[static_cast<size_t>(c)] = cf(std::polar(1.0, -2 * kPi * turns));
    }
    bins_a.resize(static_cast<size_t>(n * mode.payload_syms)), bins_b.resize(bins_a.size());
  }

  long hop_of(long s) const { return static_cast<long>(std::floor(static_cast<double>(nonce + s) / m->hop_every)) - nonce / m->hop_every; }
  int channel(const Order &o, long hop) const { return o[static_cast<size_t>(((index + hop) % kHopLength + kHopLength) % kHopLength)]; }

  // Slot s is the new slot 0, and begins at x
  void move_to(long s, double x) {
    index = static_cast<int>(((index + hop_of(s)) % kHopLength + kHopLength) % kHopLength);
    nonce = static_cast<int>(((nonce + s) % 256 + 256) % 256), at = x;
    utc = utc_end - (static_cast<double>(fed) - at) / kFoldFs;
  }

  // The packet after a slot that is left to the receiver: at its time if the radio heard an answer there, `lag` samples later if it heard none
  // (MEASURED on one radio: 55 us, at all rates)
  static constexpr double kLag = 55e-6 * kFoldFs;
  double lag = kLag;
  bool waited = false; // the last one was late
  bool unsure = false; // the clock was set by such a packet: it may be the late ones' time
  bool after(long s) const { return ratio && static_cast<uint8_t>(nonce + s - 1) % ratio == 0; }

  // The Scanner's packet of slot s, at x, was not read here: is the clock wrong? Two in a row have to say the same (one can be noise)
  double off_[2] = {0, 0};
  void compare(long s, double x) {
    double off = x - at - static_cast<double>(s) * period;
    const bool late = after(s) && off > kWobble * kChip && off < 0.1 * period; // (more: the radio began anew)
    if (late)
      off -= lag;
    if (std::abs(off) < (kWobble - 2) * kChip) // (it knows its time to some us)
      return;
    if (std::abs(off - std::exchange(off_[late], off)) > (kWobble - 2) * kChip)
      return;
    off_[late] = 0;
    if (!late)
      at += off, theirs.known = false, unsure = after(s);
    else
      lag += off;
  }

  double hz_of(int ch) const { return (wide == 1 ? offset(ch) : channel_mhz(ch) * 1e6 - centre) + cfo; } // (one just outside the span folds back into it)
  bool fits(const Order &o, long hop, double mhz) const { // could the packet the Scanner heard there be of this hop?
    const int ch = static_cast<int>(std::lround(mhz - 2400.4)), of = channel(o, hop);
    const int apart = wide > 1 ? static_cast<int>(scan_fs(kFoldFs * static_cast<double>(wide)) / 1e6) : 5; // (as the Scanner's samples are folded)
    return ((ch - of) % apart + apart) % apart == 0;
  }

  // As mix(), from 80 or 20 MS/s. The filter: two boxes of 0.2 us after each other. All that would fold onto the channel lies around the multiples
  // of 5 MHz, where they let nothing through (38 dB down at 0.5 MHz beside one)
  static constexpr int kMost = 16; // samples of the ring to one of 5 MS/s
  void narrow(const std::vector<uint32_t> &ring_w, uint64_t s0, size_t len, double hz, std::vector<cf> &to) const {
    to.resize(len);
    const double w = -2 * kPi * hz / (kFoldFs * static_cast<double>(wide)), step = w * static_cast<double>(wide);
    const int half = static_cast<int>(wide), kNarrow = 2 * half;
    alignas(16) float re[4 * kMost], im[4 * kMost]; // (each twice: beside the samples' two halves)
    for (int k = 0; k < kNarrow; k++) {
      const double h = k == 0 ? 0 : static_cast<double>(half - std::abs(k - half)) / (half * half), at_k = w * (k - half);
      re[2 * k] = re[2 * k + 1] = static_cast<float>(h * std::cos(at_k)), im[2 * k] = im[2 * k + 1] = static_cast<float>(h * std::sin(at_k));
    }
    constexpr size_t kSome = 32; // outputs at a time: their samples stay in the first cache
    cf turn[kSome], loose[(kSome + 2) * kMost];
    for (size_t i = 0; i < kSome; i++)
      turn[i] = cf(std::polar(1.0, step * static_cast<double>(i)));
    const size_t size = ring_w.size();
    float *const l = reinterpret_cast<float *>(loose);
    for (size_t i = 0; i < len; i += kSome) {
      const size_t e = std::min(kSome, len - i), all = (e + 2) * wide;
      for (size_t j = 0, o = static_cast<size_t>(((s0 + i) * wide + size - wide) % size); j < all; o = 0) {
        const size_t k = std::min(all - j, size - o);
        const uint32_t *q = &ring_w[o];
        for (size_t c = 0; c < k; c++)
          l[2 * (j + c)] = static_cast<float>(static_cast<int32_t>(q[c] << 20) >> 20), l[2 * (j + c) + 1] = static_cast<float>(static_cast<int32_t>(q[c] << 8) >> 20);
        j += k;
      }
      const cf base(std::polar(1.0, step * static_cast<double>(i)));
      for (size_t j = 0; j < e; j++) {
        const float *x = l + 2 * j * wide;
        v4 a{}, b{};
        for (int k = 0; k < 2 * kNarrow; k += 4) {
          const v4 v = *reinterpret_cast<const v4 *>(x + k);
          a += v * *reinterpret_cast<const v4 *>(re + k), b += v * *reinterpret_cast<const v4 *>(im + k);
        }
        const cf y = cf(a[0] + a[2] - b[1] - b[3], a[1] + a[3] + b[0] + b[2]) * (base * turn[j]);
        to[i + j] = mirror ? std::conj(y) : y;
      }
    }
  }

  // len samples from s0 on, a channel's centre brought to 0 Hz (a mirrored link's turned round)
  void mix(bool second, uint64_t s0, size_t len, double hz, std::vector<cf> &to) {
    if (wide > 1)
      return narrow(second ? words_b : words_a, s0, len, hz, to);
    const std::vector<cf> &ring = second ? ring_b : ring_a;
    to.resize(len + 16);
    const double w = -2 * kPi * hz / kFoldFs;
    float cs[32], sn[32]; // (each twice: beside the samples' two halves)
    for (int i = 0; i < 16; i++)
      cs[2 * i] = cs[2 * i + 1] = static_cast<float>(std::cos(w * i)), sn[2 * i] = sn[2 * i + 1] = static_cast<float>(std::sin(w * i));
    const float s2 = mirror ? -1.F : 1.F;
    cf round[16];
    for (size_t i = 0; i < len; i += 16) {
      const float c0 = static_cast<float>(std::cos(w * static_cast<double>(i))), s0_ = static_cast<float>(std::sin(w * static_cast<double>(i)));
      const size_t o = static_cast<size_t>((s0 + i) % kRing);
      const cf *from = &ring[o];
      if (o + 16 > kRing) {
        for (size_t k = 0; k < 16; k++)
          round[k] = ring[(o + k) % kRing];
        from = round;
      }
      const float *x = reinterpret_cast<const float *>(from);
      float *y = reinterpret_cast<float *>(&to[i]);
      for (int k = 0; k < 32; k += 4) {
        const v4 v = *reinterpret_cast<const v4 *>(x + k), a = *reinterpret_cast<const v4 *>(cs + k), b = *reinterpret_cast<const v4 *>(sn + k);
        const v4 c = a * c0 - b * s0_, d = a * s0_ + b * c0, swapped = __builtin_shufflevector(v, v, 1, 0, 3, 2);
        const v4 even = {-1, s2, -1, s2}, sign = {1, s2, 1, s2};
        *reinterpret_cast<v4 *>(y + k) = v * c * sign + swapped * d * even;
      }
    }
    to.resize(len);
  }
  // `count_` samples, one a chip, from `t` on (in samples of x)
  static void chips(const std::vector<cf> &x, double t, size_t count_, cf *to) {
    const Kernel &k = kernel();
    for (size_t c = 0; c < count_; c++) {
      const double u = t + static_cast<double>(c) * kChip, f = std::floor(u);
      const float *h = k.h[static_cast<int>(std::lround((u - f) * kPhases))];
      const float *s = reinterpret_cast<const float *>(&x[static_cast<size_t>(static_cast<long>(f) - (kTaps / 2 - 1))]);
      v4 re{}, im{};
      for (int i = 0; i < kTaps; i += 4) {
        const v4 a = *reinterpret_cast<const v4 *>(s + 2 * i), b = *reinterpret_cast<const v4 *>(s + 2 * i + 4), g = *reinterpret_cast<const v4 *>(h + i);
        re += __builtin_shufflevector(a, b, 0, 2, 4, 6) * g, im += __builtin_shufflevector(a, b, 1, 3, 5, 7) * g;
      }
      to[c] = {sum(re), sum(im)};
    }
  }
  void spectrum(const cf *x, cf *to) {
    for (int c = 0; c < n; c++) {
      const cf d = down[static_cast<size_t>(c)];
      buf[c][0] = x[c].real() * d.real() - x[c].imag() * d.imag(), buf[c][1] = x[c].real() * d.imag() + x[c].imag() * d.real();
    }
    fftwf_execute(plan);
    std::memcpy(static_cast<void *>(to), buf, static_cast<size_t>(n) * sizeof *to);
  }

  // How far above bin v a tone is, from it and its neighbours (up / all). A packet d chips later than its window is d bins further down
  static void beside(const cf *x, int v, int n, double &up, double &all) {
    const cf l = x[(v + n - 1) % n], r = x[(v + 1) % n], den = 2.F * x[v] - l - r;
    up += static_cast<double>((std::conj(den) * (l - r)).real()), all += static_cast<double>(std::norm(den));
  }

  // The preamble's symbols 2 to 9: how many chips late the packet is, and which share of the power there it has
  void preamble(const std::vector<cf> &xa, const std::vector<cf> &xb, double t, double &late, double &share, int most) {
    std::vector<cf> &c = chips_a;
    c.resize(static_cast<size_t>(n));
    std::vector<cf> spec(static_cast<size_t>(16 * n));
    std::vector<double> e(static_cast<size_t>(n), 0.0);
    double all = 0;
    for (int i = 0; i < 16; i++) {
      cf *s = &spec[static_cast<size_t>(i * n)];
      chips(i & 1 && two ? xb : xa, t + (2 + i / 2) * n * kChip, static_cast<size_t>(n), c.data());
      spectrum(c.data(), s);
      for (int v = 0; v < n; v++)
        e[static_cast<size_t>(v)] += static_cast<double>(std::norm(s[v])), all += static_cast<double>(std::norm(s[v]));
    }
    int best = 0;
    for (int d = -most; d <= most; d++)
      if (e[static_cast<size_t>((d + n) % n)] > e[static_cast<size_t>((best + n) % n)])
        best = d;
    double up = 0, den = 0;
    for (int i = 0; i < 16; i++)
      beside(&spec[static_cast<size_t>(i * n)], (best + n) % n, n, up, den);
    const double e0 = e[static_cast<size_t>((best + n) % n)];
    share = e0 / std::max(all, 1e-9), late = -(best + (den > 0 ? std::clamp(up / den, -0.6, 0.6) : 0));
  }

  // A carrier e bins higher than thought and a packet e chips later than thought look the same in the preamble, but not in a symbol whose chirp
  // wraps in its middle. So: e, of the packet whose payload (syms) begins at t, tried from -most to most
  double apart(double t, double most, double step) {
    double best = 0, top = -1, before = 0, after = 0, last = 0;
    bool next = false;
    chips_a.resize(static_cast<size_t>(n));
    for (double e = -most; e <= most + 1e-9; e += step) {
      double all = 0;
      const cf turn(std::polar(1.0, -2 * kPi * e / n));
      for (int i = 0; i < m->payload_syms; i++)
        for (const std::vector<cf> *x : {&mixed_a, &mixed_b}) {
          if (x == &mixed_b && !two)
            continue;
          chips(*x, t + e * kChip + i * n * kChip, static_cast<size_t>(n), chips_a.data());
          cf at_v = 0, w(1), up(std::polar(1.0, -2 * kPi * syms[static_cast<size_t>(i)] / n));
          up *= turn;
          for (int c = 0; c < n; c++)
            at_v += chips_a[static_cast<size_t>(c)] * down[static_cast<size_t>(c)] * w, w *= up;
          all += static_cast<double>(std::norm(at_v));
        }
      if (next)
        after = all, next = false;
      if (all > top)
        top = all, best = e, before = last, after = all, next = true;
      last = all;
    }
    const double den = before - 2 * top + after;
    return best + (den < 0 && std::abs(best) < most - 1e-9 ? 0.5 * step * (before - after) / den : 0);
  }
  void carrier(double e) { cfo += (mirror ? -1 : 1) * e * kBw / n; }

  // The energy of each value a symbol can have, from both antennas' correlations: weighed by the inverse of their covariance in this very symbol.
  // With noise alone that is each antenna by its noise; under one strong emitter its direction is taken out. drop: that direction left out altogether
  void energies(const cf *xa, const cf *xb, const cf *sa, const cf *sb, bool drop, float &power) {
    float aa = 0, bb = 0;
    cf ab = 0;
    if (!two) {
      for (int c = 0; c < n; c++)
        aa += std::norm(xa[c]);
      power = aa;
      for (int v = 0; v < n; v++)
        energy[static_cast<size_t>(v)] = std::norm(sa[v]) / (static_cast<float>(n) * std::max(aa, 1e-20F));
      return;
    }
    for (int c = 0; c < n; c++)
      aa += std::norm(xa[c]), bb += std::norm(xb[c]), ab += xa[c] * std::conj(xb[c]);
    power = aa + bb;
    const float det = std::max(aa * bb - std::norm(ab), 1e-6F * aa * bb + 1e-20F), scale = 1.F / static_cast<float>(n);
    for (int v = 0; v < n; v++)
      energy[static_cast<size_t>(v)] = scale * (bb * std::norm(sa[v]) + aa * std::norm(sb[v]) - 2 * (std::conj(sa[v]) * ab * sb[v]).real()) / det;
    if (!drop || std::norm(ab) < 1e-12F * aa * bb)
      return;
    const float half = 0.5F * (aa + bb), most = half + std::sqrt(0.25F * (aa - bb) * (aa - bb) + std::norm(ab));
    const cf v1 = ab, v2(most - aa, 0);
    const float len = std::norm(v1) + std::norm(v2);
    for (int v = 0; v < n; v++)
      energy[static_cast<size_t>(v)] = std::max(0.F, energy[static_cast<size_t>(v)] - scale * std::norm(std::conj(v1) * sa[v] + std::conj(v2) * sb[v]) / (len * most));
  }

  // The payload, its first symbol at t. good: how much of the strongest values' energy the packet's own have (1: each is the strongest)
  struct Read {
    uint8_t raw[kFullBytes] = {0};
    float good = 0, power = 0, least = 0; // (least: of its quietest symbol)
    bool emitter = false;
  };
  void payload(double t, bool drop, bool have, Read &r) {
    const size_t len = static_cast<size_t>(n * m->payload_syms);
    if (!have) {
      chips_a.resize(len), chips_b.resize(len);
      chips(mixed_a, t, len, chips_a.data());
      if (two)
        chips(mixed_b, t, len, chips_b.data());
      for (int i = 0; i < m->payload_syms; i++) {
        spectrum(&chips_a[static_cast<size_t>(i * n)], &bins_a[static_cast<size_t>(i * n)]);
        if (two)
          spectrum(&chips_b[static_cast<size_t>(i * n)], &bins_b[static_cast<size_t>(i * n)]);
      }
    }
    const int words = 2 * m->bytes;
    float bit[2 * kFullBytes * 8 + 16] = {0};
    std::vector<float> &all = kept;
    all.resize(len);
    r.power = 0, r.emitter = false, r.least = 1e30F;
    int k = 0;
    for (int i = 0; i < m->payload_syms; i++) {
      const size_t o = static_cast<size_t>(i * n);
      float p;
      energies(&chips_a[o], &chips_b[o], &bins_a[o], &bins_b[o], false, p);
      const bool over = level > 0 && p > kOver * level * static_cast<float>(n);
      r.emitter = r.emitter || over;
      if (drop && over)
        energies(&chips_a[o], &chips_b[o], &bins_a[o], &bins_b[o], true, p);
      r.power += p / static_cast<float>(len), r.least = std::min(r.least, p / static_cast<float>(n));
      std::copy(energy.begin(), energy.end(), all.begin() + static_cast<long>(o));
      const bool few = i < m->short_syms;
      const int bits = few ? m->sf - 2 : m->sf, values = 1 << bits;
      float one[8] = {0}, zero[8] = {0};
      for (int s = 0; s < values; s++) {
        const float e = energy[static_cast<size_t>(((few ? s << 2 : s) + 1) % n)];
        const int g = s ^ (s >> 1);
        for (int j = 0; j < bits; j++)
          (g >> j & 1 ? one[j] : zero[j]) = std::max(g >> j & 1 ? one[j] : zero[j], e);
      }
      for (int j = 0; j < bits && k < static_cast<int>(std::size(bit)); j++)
        bit[k++] = one[j] - zero[j];
    }
    std::memset(r.raw, 0, sizeof r.raw);
    float sure = 1e30F; // by how much the least clear half byte is ahead of any other
    for (int c = 0; c < words; c++) {
      float most = -1e30F, second = -1e30F;
      int which = 0;
      for (int x = 0; x < 16; x++) {
        float s = 0;
        for (int b = 0; b < m->code; b++)
          s += codewords()[x] >> (7 - b) & 1 ? bit[words * b + c] : -bit[words * b + c];
        if (s > most)
          second = most, most = s, which = x;
        else
          second = std::max(second, s);
      }
      sure = std::min(sure, most - second);
      r.raw[c / 2] |= static_cast<uint8_t>(which << (c % 2 ? 4 : 0));
    }
    for (int i = 0; i < m->bytes; i++)
      r.raw[i] ^= kWhiten[i];
    symbols_from_bytes(r.raw, *m, syms);
    float own = 0, top = 1e-9F;
    for (int i = 0; i < m->payload_syms; i++) {
      const auto e = all.begin() + i * n;
      own += e[syms[static_cast<size_t>(i)]], top += *std::max_element(e, e + n);
    }
    // (samples were lost there, gap(), so many that a half byte could as well be another: the rest agrees with itself, and the CRC alone would have to tell)
    r.good = sure < 1e-4F * top / static_cast<float>(m->payload_syms) ? 0 : own / top;
  }
  std::vector<float> kept;

  // Is it this link's packet by its CRC, sent in slot s? (Packet's bytes, full, type and seed)
  bool passes(const uint8_t *raw, long s, Packet &p) const {
    const int no = static_cast<int>((nonce + s) & 255), counter = ota == 4 && packet_type(raw) != kSync ? no : 0; // (ExpressLRS 4: the CRC takes it in, but for a sync packet's)
    if (m->bytes == kFullBytes) {
      std::memcpy(p.full, raw, kFullBytes);
      if (from_full(raw, p.bytes) != (link ^ counter) || crc16(raw, 11, static_cast<uint16_t>((uid[4] << 8 | uid[5]) ^ (ota == 4 ? 4 << 8 : 3) ^ counter)) != (raw[11] | raw[12] << 8))
        return false;
    } else {
      std::memcpy(p.bytes, raw, kBytes);
      const int q = seed_of(raw) ^ link ^ counter, place = static_cast<int>((nonce + s) % m->hop_every) + 1; // ("wide" switches: Scanner)
      if (q != 0 && (ota == 4 || q != place << 8 || packet_type(raw) != kSticks))
        return false;
    }
    p.type = packet_type(p.bytes), p.seed = static_cast<uint16_t>(link), p.ota = ota, p.nonce = no;
    // ExpressLRS 4: its receiver's answers have no type of their own, and look like packets with sticks. But an answer has an even packet counter, which the
    // CRC has just shown: sticks are only what has an odd one. (The rule and its measurements: elrs-pocket, src/radio/packet.h, surely_the_radio.) The others
    // as the Scanner names them
    if (ota == 4 && p.type != kSync)
      p.type = ratio && no % ratio == 0 && m->bytes == kBytes ? kTelemetry : no % 2 && p.type == kSticks ? kSticks : kData;
    return true;
  }
  // Can it set the clock and say where the link is? Not its receiver's, which keeps a time of its own: of ExpressLRS 4 any that is not sticks or a sync packet
  static bool radios(const Packet &p) { return p.type != kTelemetry && !(p.ota == 4 && p.type == kData); }
  // (a wrong one passes the CRC once in 16384 times: it is a guess then, and few symbols agree. MEASURED: 0.78 and more of 5000 right ones)
  bool ours(const Read &r, long s, Packet &p, bool answers = false) const {
    if (r.good < 0.5F || !passes(r.raw, s, p))
      return false;
    // (ExpressLRS 4 does not say byte 3; the low 6 bits of byte 5 are changed by the model match. Its CRC does not take in the counter, so it has to say the
    // slot's: a reader whose count has slipped would go on taking them, and the Scanner's copy, which shows that it has, would be dropped as given already)
    if (p.type == kSync)
      return !answers && p.bytes[2] == p.nonce && (ota == 4 ? !((p.bytes[6] ^ uid[5]) & 0xC0) : p.bytes[4] == uid[3]) && p.bytes[5] == uid[4];
    return (p.type == kTelemetry) == answers; // (its receiver's: only in its slots)
  }
  void mix_both(uint64_t s0, size_t len, double hz) {
    mix(false, s0, len, hz, mixed_a);
    if (two)
      mix(true, s0, len, hz, mixed_b);
  }

  // Slot s, whose packet is in the ring: read; true: into p. The clock goes along
  bool slot(long s, Packet &p) {
    const bool two_times = after(s);
    if (slot(s, p, two_times && waited ? lag : 0)) {
      unsure = unsure && two_times && !waited, off_[two_times && waited] = 0;
      return true;
    }
    if (two_times && slot(s, p, waited ? 0 : lag)) {
      waited = !waited, unsure = unsure && !waited, off_[waited] = 0; // (late to this clock: then it is the others')
      return true;
    }
    if (unsure && slot(s, p, -lag)) {
      late_ -= lag, unsure = waited = theirs.known = false;
      return true;
    }
    for (const double off : {-1.5 * kWobble * kChip, 1.5 * kWobble * kChip})
      if (loose && slot(s, p, off)) {
        late_ += off;
        return true;
      }
    return false;
  }
  bool slot(long s, Packet &p, double later) {
    const double begin = at + static_cast<double>(s) * period + later;
    const int ch = channel(orders[0], hop_of(s));
    const double lead = kTaps + (24 + kWobble) * kChip, first = begin - lead; // (some chips before it: the noise)
    const auto s0 = static_cast<uint64_t>(std::max(0.0, std::floor(first)));
    const size_t len = static_cast<size_t>(lead + m->burst_s() * kFoldFs) + kDue + kTaps / 2;
    if (first < 0 || s0 + len > fed || fed - s0 > kRing)
      return false;
    const double hz = hz_of(ch), t = begin - static_cast<double>(s0);
    mix_both(s0, len, hz);
    // (with an emitter or little signal in the preamble the clock alone says when)
    double late = 0, share = 0;
    preamble(mixed_a, mixed_b, t, late, share, std::min(kWobble, n / 2 - 1));
    const bool timed = share > 6.0 / n;
    if (!timed)
      late = 0;
    const double from = t + late * kChip + (m->preamble + 4.25 + m->fine_syms) * n * kChip;
    Read r;
    payload(from, false, false, r);
    bool ok = ours(r, s, p);
    if (!ok && r.emitter && two) { // (on clipped samples an emitter has no one direction: then the first way is the better one)
      Read q;
      payload(from, true, true, q);
      if (ok = ours(q, s, p); ok)
        counts.again++, q.power = r.power, r = q;
    }
    // the noise before the packet, in its channel (not where samples were lost, gap(): with such holes in step with the packets it would sink for ever)
    float quiet = 0;
    bool hole = false;
    cf few[16];
    for (const std::vector<cf> *x : {&mixed_a, &mixed_b}) {
      if (x == &mixed_b && !two)
        continue;
      chips(*x, static_cast<double>(kTaps) / 2 + 1, 16, few);
      for (const cf &c : few)
        quiet += std::norm(c) / 16, hole = hole || std::norm(c) == 0;
    }
    if (!hole && (ok || later == 0)) // (looked for too late, its own beginning would lie there)
      floor_ = floor_ <= 0 ? quiet : floor_ * (quiet > floor_ ? 1.03F : 0.9F);
    if (!ok)
      return false;
    double up = 0, den = 0;
    for (int i = 0; i < m->payload_syms; i++) {
      beside(&bins_a[static_cast<size_t>(i * n)], syms[static_cast<size_t>(i)], n, up, den);
      if (two)
        beside(&bins_b[static_cast<size_t>(i * n)], syms[static_cast<size_t>(i)], n, up, den);
    }
    if (den > 0)
      late -= std::clamp(up / den, -0.6, 0.6);
    // (all of its symbols too strong: it is the link that has become louder, or an emitter over all of the packet: so by a tenth at most)
    const float now = r.emitter ? std::min(r.least, 2 * level) : r.power;
    level = level > 0 ? 0.9F * level + 0.1F * now : now;
    told(p);
    p.db = 10 * std::log10(std::max(level, 1e-9F) / std::max(floor_, 1e-9F));
    p.rate_hz = m->rate_hz, p.mhz = channel_mhz(ch), p.dur_us = m->burst_s() * 1e6;
    const double back = (static_cast<double>(fed) - begin) / kFoldFs;
    p.t = t_end - back, p.t_utc = utc_end - back;
    // (a transmitter's own beat wanders by a quarter of a chip)
    // (the carriers' difference, now and then: they warm up)
    double e = 0;
    if (!r.emitter && counts.read % 16 == 0)
      e = 0.3 * std::clamp(apart(from, 0.2, 0.2), -0.3, 0.3), carrier(e);
    late *= kChip;
    if (!loose)
      period = std::clamp(period + 0.002 * late, m->slot_us * 5.0 * (1 - 1e-4), m->slot_us * 5.0 * (1 + 1e-4));
    else if (timed)
      slip += 0.1 * late;
    heard = begin, late_ = (loose && timed ? 1 : 0.2) * late + e * kChip;
    loose = loose && !timed;
    if (later > 0 && later == lag)
      lag += 0.1 * late;
    return true;
  }
  double late_ = 0; // of its packet, the part the clock goes along with
  // After a gap of about so many samples: the next packet sets the clock. slip: how far off such gaps are on average
  bool loose = false;
  double slip = 0;

  // Slot s is its receiver's: an answer in it? That one keeps a time and a carrier of its own. Until they are known its sync word is looked for, but
  // only on this channel, and from half a gap before to half a gap after the slot's own time; then it is read as the link's packets are
  double early() const { return 0.8 * std::max(0.0, period - m->burst_s() * kFoldFs); }
  bool answer(long s, Packet &p) {
    const double begin = at + static_cast<double>(s) * period, first = begin - early();
    const auto s0 = static_cast<uint64_t>(std::max(0.0, std::floor(first)));
    const size_t len = static_cast<size_t>(m->burst_s() * kFoldFs + 2 * early()) + kTaps;
    if (first < 0 || s0 + len > fed || fed - s0 > kRing)
      return false;
    const int ch = channel(orders[0], hop_of(s));
    const double body = (m->preamble + 4.25 + m->fine_syms) * n * kChip, t = begin - static_cast<double>(s0);
    bool ok = false;
    double off = 0, power = 0;
    theirs.known = theirs.known && std::abs(theirs.late) < early() - kTaps - kWobble * kChip; // (all that is read lies in the samples taken)
    if (theirs.known) {
      mix_both(s0, len, hz_of(ch) + theirs.cfo);
      double late = 0, share = 0;
      off = theirs.late;
      preamble(mixed_a, mixed_b, t + off, late, share, std::min(kWobble, n / 2 - 1));
      if (share > 6.0 / n)
        off += late * kChip;
      else
        late = 0;
      Read r;
      payload(t + off + body, false, false, r);
      ok = ours(r, s, p, true), power = static_cast<double>(r.power);
      if (!ok && r.emitter && two)
        payload(t + off + body, true, true, r), ok = ours(r, s, p, true);
      if (ok)
        theirs.late += 0.3 * late * kChip;
    }
    if (!ok) {
      mix_both(s0, len, hz_of(ch));
      Demod::Info info;
      uint8_t raw[kFullBytes] = {0};
      const size_t head = static_cast<size_t>((m->preamble + 5) * m->symbol_s() * kFoldFs + 2 * early());
      if (!demod->run(mixed_a.data(), two ? mixed_b.data() : nullptr, 1, len, 0, syms, &info, head) || !bytes_from_symbols(syms.data(), *m, raw) || !passes(raw, s, p) || p.type != kTelemetry)
        return false;
      symbols_from_bytes(raw, *m, syms);
      theirs.cfo = (mirror ? -1 : 1) * info.cfo_hz;
      mix_both(s0, len, hz_of(ch) + theirs.cfo);
      const double e = apart(info.first_sample + body, 1.5, 0.125);
      theirs.cfo += (mirror ? -1 : 1) * e * kBw / n, off = info.first_sample - t + e * kChip;
      theirs.late = off, theirs.known = true;
      cf few[32];
      for (int i = 0; i < 4; i++) // (its preamble's)
        for (const std::vector<cf> *x : {&mixed_a, &mixed_b})
          if (x == &mixed_a || two) {
            chips(*x, std::max(info.first_sample + (3 + 2 * i) * n * kChip, kTaps / 2.0), 32, few);
            for (const cf &c : few)
              power += static_cast<double>(std::norm(c)) / 128;
          }
    }
    p.rate_hz = m->rate_hz, p.mhz = channel_mhz(ch), p.dur_us = m->burst_s() * 1e6;
    p.db = static_cast<float>(10 * std::log10(std::max(power, 1e-9) / std::max(static_cast<double>(floor_), 1e-9)));
    const double back = (static_cast<double>(fed) - begin - off) / kFoldFs;
    p.t = t_end - back, p.t_utc = utc_end - back;
    return true;
  }
  struct {
    bool known = false;
    double cfo = 0, late = 0; // against the link's (Hz, samples)
  } theirs;
  std::unique_ptr<Demod> demod;

  bool was_given(int nonce_, double begin) const {
    const size_t k = static_cast<size_t>(nonce_ & 127);
    return given[k] && std::abs(given_at[k] - begin) < 0.4 * period;
  }
  void give(int nonce_, double begin) {
    const size_t k = static_cast<size_t>(nonce_ & 127);
    given[k] = 1, given_at[k] = begin;
  }

  void leave() { state = State::Waits, orders.clear(); }

  // Its UID: bytes 3 and 4 as they are, 5 from the seed (the packet's own is changed by the model match); byte 2 is not in it
  // ExpressLRS 4: the rate's number where byte 3 was, so neither is that; a radio that is about to go to another rate names that one, and is not begun with
  // How often its receiver answers: changed at will while it flies (arming does)
  void told(const Packet &p) {
    if (const int code = p.bytes[ota == 4 ? 4 : 3] >> 1 & 7; p.type == kSync)
      ratio = code ? 256 >> code : 0;
  }
  void sync(const Packet &p, double x) {
    const int v = p.ota == 4 ? 4 : 3, s = p.seed ^ (v == 4 ? 4 << 8 : 3);
    if (((s >> 8) ^ p.bytes[5]) & 0x3F || p.bytes[1] >= kHopLength || (v == 4 && p.bytes[3] != number4(p.rate_hz)))
      return;
    const Uid u{0, 0, 0, v == 4 ? uint8_t{0} : p.bytes[4], p.bytes[5], static_cast<uint8_t>(s)};
    const Mode *mode = mode_for(p.rate_hz);
    Uid mine; // the binding phrase's, if one is typed in: is it this link's? Then the order is known as well, without a hop heard
    for (size_t i = 0; i < 6; i++)
      mine[i] = static_cast<uint8_t>(yours >> 8 * (5 - i));
    const bool own = yours && u[4] == mine[4] && u[5] == mine[5] && (v == 4 || u[3] == mine[3]);
    const bool known = !orders.empty() && u == uid && v == ota && mode == m && state != State::Learns; // (then: the same order)
    if (state == State::Learns && !own && u == uid && v == ota && mode == m) {
      const long k = std::lround((x - at) / period);
      if (static_cast<uint8_t>(nonce + k) == p.bytes[2] && (index + hop_of(k)) % kHopLength == p.bytes[1])
        return; // as known
    }
    rate(*mode);
    if (u != uid)
      lag = kLag, waited = false;
    uid = u, ota = v, mirror = !(u[5] & 1), told(p), counted = true;
    at = x, cfo = p.cfo_hz, nonce = p.bytes[2], index = p.bytes[1], heard = x;
    utc = utc_end - (static_cast<double>(fed) - at) / kFoldFs;
    if (!known)
      period = m->slot_us * 5.0, level = floor_ = 0, theirs = {};
    if (!known && own) { // (another's with the same two bytes: its hops do not fit, Checks leaves it, and each of its sync packets begins this anew)
      orders = {hop_sequence(mine, v)}, state = State::Checks, right = wrong = 0, voted = 0;
    } else if (!known) {
      orders.resize(v == 4 ? 0 : 128); // (the generator drops the top bit: the other 128 are the same ones)
      for (int i = 0; i < 128 && v == 3; i++) {
        Uid w = u;
        w[2] = static_cast<uint8_t>(i), orders[static_cast<size_t>(i)] = hop_sequence(w);
      }
      score.assign(orders.size(), 0), votes = 0, voted = 0, state = State::Learns;
      made = v == 4 ? 0 : kOrders4, first.clear();
      return;
    }
    begin_reading(p, x);
  }

  // From the Scanner's packet p at x (slot 0): its exact time and carrier
  void begin_reading(const Packet &p, double x) {
    const double lead = 40 * kChip;
    const auto s0 = static_cast<uint64_t>(std::max(0.0, std::floor(x - lead)));
    const size_t len = static_cast<size_t>(2 * lead + m->burst_s() * kFoldFs) + kTaps;
    if (s0 + len > fed || fed - s0 > kRing || x < lead)
      return;
    mix_both(s0, len, hz_of(channel(orders[0], 0)));
    double late = 0, share = 0;
    preamble(mixed_a, mixed_b, x - static_cast<double>(s0), late, share, std::min(n / 4, 32)); // (the samples taken reach 40 chips to each side)
    if (share < 6.0 / n)
      return; // (another one then)
    symbols_from_bytes(m->bytes == kFullBytes ? p.full : p.bytes, *m, syms);
    const double e = apart(x - static_cast<double>(s0) + late * kChip + (m->preamble + 4.25 + m->fine_syms) * n * kChip, 1.5, 0.125);
    carrier(e), move_to(0, x + (late + e) * kChip);
    unsure = after(0), off_[0] = off_[1] = 0;
    heard = at, state = State::Follows, right = wrong = 0;
  }

  // The Scanner's packets of the link, before a slot of it is read by itself: where it is
  void learn(const Packet &p, double x) {
    const double s = std::round((x - at) / period), err = x - at - s * period;
    if (std::abs(err) > 0.3 * period)
      return;
    const long k = static_cast<long>(s), hop = hop_of(k);
    if (k < 0 || hop == voted)
      return; // (one vote a hop: its packets are all on one channel)
    voted = hop, heard = x;
    if (state == State::Checks) {
      const bool is = fits(orders[0], hop, p.mhz);
      is ? right++ : wrong++;
      if (wrong > 2)
        return leave();
      if (is && right > 2 * wrong + 2)
        cfo = p.cfo_hz, move_to(k, x), voted = 0, begin_reading(p, x);
      return;
    }
    votes++;
    for (size_t i = 0; i < orders.size(); i++)
      score[i] += fits(orders[i], hop, p.mhz);
    if (made < kOrders4 && (first.push_back({hop, p.mhz}), first.size() == kFirst))
      made_from = fed;
    const auto best = std::max_element(score.begin(), score.end());
    const int top = orders.empty() ? 0 : *best;
    // (another order fits one hop in five, or in ten or twenty)
    const int enough = wide > 1 ? 6 : 8, more = 4;
    if (made == kOrders4 && top >= enough && top * 10 >= votes * 7 && std::count_if(score.begin(), score.end(), [&](int o) { return o > top - more; }) == 1) {
      const Order o = orders[static_cast<size_t>(best - score.begin())];
      orders = {o}, cfo = p.cfo_hz, move_to(k, x), voted = 0;
      state = State::Checks, right = 3, wrong = 0;
      begin_reading(p, x);
    } else if (votes > 60 + static_cast<int>(first.size())) {
      leave(); // (none of them: the next sync packet begins it anew)
    }
  }

  // ExpressLRS 4's orders, 66 to each millisecond of samples and 256 at a time: all at once would hold a small processor up for longer than its samples
  // wait. (The Scanner can name a wrong channel for a packet: an order that misses some hops stays, as in the vote)
  void make() {
    const auto to = std::min<uint64_t>({kOrders4, static_cast<uint64_t>(made) + 256, (fed - made_from) / 76});
    for (const long all = static_cast<long>(first.size()); first.size() >= kFirst && static_cast<uint64_t>(made) < to; made++) {
      Uid w = uid;
      w[2] = static_cast<uint8_t>(made >> 8), w[3] = static_cast<uint8_t>(made);
      const Order o = hop_sequence(w, 4);
      const auto n = std::count_if(first.begin(), first.end(), [&](const auto &e) { return fits(o, e.first, e.second); });
      if (n >= all - std::max(1L, all * 3 / 10))
        orders.push_back(o), score.push_back(static_cast<int>(n));
    }
  }

  int chose = -2; // wanted, the last time
  uint64_t faded = 0;
  void choose(const std::vector<Packet> &pk, int wanted) {
    if (pk.empty() && wanted == chose)
      return; // (most banks: the table is long)
    chose = wanted;
    for (const Packet &p : pk)
      if (p.type == kSticks)
        count[p.seed & 0x3FFF]++;
    if (static_cast<double>(fed - std::min(fed, faded)) > kFade * kFoldFs) {
      faded = fed;
      for (int &c : count)
        c /= 2;
    }
    int want = wanted;
    if (want < 0) {
      // Never while this one's slots are read: only the Scanner's packets count here, and of a weak link it sees next to none. Then another one that is
      // heard by far the more, and not for a few packets read wrong
      const auto most = std::max_element(count.begin(), count.end());
      const bool stays = link >= 0 && (state == State::Follows || (state != State::Waits && (*most < 20 || count[static_cast<size_t>(link & 0x3FFF)] * 4 > *most)));
      want = stays ? link : *most == 0 ? -1 : static_cast<int>(most - count.begin());
    }
    if (want != link)
      link = want, leave();
  }

  void take(const uint64_t *w, bool both, size_t len) {
    two = both;
    for (size_t i = 0; i < len / wide * wide;) {
      const size_t o = static_cast<size_t>(fed * wide % words_a.size()), k = std::min(len / wide * wide - i, words_a.size() - o);
      uint32_t *to = &words_a[o];
      for (size_t j = 0; j < k; j++)
        to[j] = static_cast<uint32_t>(w[i + j]);
      to = &words_b[o];
      for (size_t j = 0; both && j < k; j++)
        to[j] = static_cast<uint32_t>(w[i + j] >> 24);
      i += k, fed += k / wide;
    }
  }
  void take(const cf *a, const cf *b, size_t len) {
    two = b;
    for (size_t i = 0; i < len;) {
      const size_t o = static_cast<size_t>(fed % kRing), k = std::min(len - i, kRing - o);
      std::copy_n(a + i, k, ring_a.begin() + static_cast<long>(o));
      if (b)
        std::copy_n(b + i, k, ring_b.begin() + static_cast<long>(o));
      i += k, fed += k;
    }
  }
  void look(double t, double u, std::vector<Packet> &pk, int wanted) { // (after take())
    t_end = t, utc_end = u;
    choose(pk, wanted);
    if (link < 0)
      return;
    const auto place = [&](const Packet &p) { return static_cast<double>(fed) - (t_end - p.t) * kFoldFs; };
    std::vector<Packet> own;
    // (the slots first, whose packets are most of them)
    const auto read_slots = [&] {
      while (state == State::Follows) {
        const int no = nonce + 1;
        const bool answers = ratio && no % ratio == 0;
        const double begin = at + period;
        if (begin + (after(1) ? lag : 0) + m->burst_s() * kFoldFs + kDue + kTaps + (answers ? early() + kTaps : 0) >= static_cast<double>(fed))
          break;
        Packet p;
        late_ = 0;
        const bool ok = answers ? answer(1, p) : slot(1, p);
        counts.slots += !answers, counts.read += ok && !answers, counts.asked += answers, counts.answers += ok && answers;
        move_to(1, begin + late_);
        if (ok && (p.type == kSync || ota == 4)) // (it says the counter, or has it in its CRC)
          counted = true;
        else if (!counted)
          p.nonce = -1;
        if (ok && !was_given(no, begin))
          own.push_back(p);
        if (ok)
          give(no, begin);
        if (at - heard > kQuiet * kFoldFs)
          state = State::Checks, right = wrong = 0, voted = 0;
      }
    };
    read_slots();
    for (size_t i = 0; i < pk.size(); i++) {
      Packet &p = pk[i];
      if (p.seed != link)
        continue;
      const double x = place(p);
      if (state == State::Follows && p.rate_hz == m->rate_hz) {
        const long k = std::lround((x - at) / period);
        if (std::abs(x - at - static_cast<double>(k) * period) < (p.type == kTelemetry ? 0.4 : 0.3) * period) {
          const int no = static_cast<int>(((nonce + k) % 256 + 256) % 256);
          if (was_given(no, x)) {
            pk.erase(pk.begin() + static_cast<long>(i--));
            continue;
          }
          if (radios(p))
            compare(k, x);
          // One that was not read here is a witness: is it where the count says, and what? ExpressLRS 4 has the counter in its CRC, 3 with "wide"
          // switches its place in the hop. If not, the count has slipped (a hole that was not counted), and says nothing until the next sync packet
          const int q = seed_of(p.bytes) ^ link;
          if (p.type != kSync && !(fits(orders[0], hop_of(k), p.mhz) && (ota == 4 ? q == no : q == 0 || q >> 8 == no % m->hop_every + 1)))
            counted = false;
          give(no, x), told(p), p.nonce = p.type == kSync ? p.bytes[2] : counted ? no : -1;
        }
        // (a transmitter that began anew says so)
        if (p.type == kSync && (static_cast<uint8_t>(nonce + k) != p.bytes[2] || (index + hop_of(k) + kHopLength) % kHopLength != p.bytes[1]))
          sync(p, x);
      } else if (p.type == kSync) {
        sync(p, x);
      } else if (state != State::Waits && state != State::Follows && radios(p) && p.rate_hz == m->rate_hz) {
        learn(p, x);
      } else if (state == State::Follows && radios(p) && p.rate_hz != m->rate_hz) {
        if (at - heard > 0.2 * kFoldFs)
          leave(); // (at another rate now: its next sync packet)
      }
    }
    read_slots();
    if (state == State::Learns)
      make();
    if ((state == State::Learns && static_cast<double>(fed) - heard > 5 * kFoldFs) || (state == State::Checks && static_cast<double>(fed) - heard > kForget * kFoldFs))
      leave();
    pk.insert(pk.end(), own.begin(), own.end());
    std::stable_sort(pk.begin(), pk.end(), [](const Packet &x, const Packet &y) { return x.t < y.t; });
  }

  void gap(uint64_t lost, bool about) { // (nothing old may lie there)
    if (about && state == State::Follows)
      at += slip, loose = true;
    for (uint64_t i = 0; i < std::min<uint64_t>(lost, kRing * wide); i++)
      if (wide > 1)
        words_a[(fed * wide + i) % words_a.size()] = words_b[(fed * wide + i) % words_a.size()] = 0;
      else
        ring_a[(fed + i) % kRing] = ring_b[(fed + i) % kRing] = 0;
    fed += lost / wide;
  }
  void reset(double fs, double centre_hz) {
    wide = static_cast<size_t>(std::lround(fs / kFoldFs)), centre = centre_hz;
    ring_a.assign(wide > 1 ? 0 : kRing, 0), ring_b.assign(wide > 1 ? 0 : kRing, 0);
    words_a.assign(wide > 1 ? kRing * wide : 0, 0), words_b.assign(words_a.size(), 0);
    if (state == State::Follows)
      state = State::Checks;
    else if (state == State::Learns)
      leave();
    right = wrong = 0, voted = -1, again = true, counted = false;
    given.fill(0);
    fed = faded = 0;
  }
  bool again = false; // `at` is of the samples before: `utc` counts (the first feed puts it right)
  void begins(size_t n_, double utc_end_) {
    if (!again)
      return;
    again = false;
    const double begin = utc_end_ - static_cast<double>(n_) / (kFoldFs * static_cast<double>(wide));
    at = (utc - begin) * kFoldFs, heard = 0; // (its last slot, on the new samples' clock: before the first of them)
    if (state == State::Checks && begin - utc > kForget)
      leave();
  }
};

ElrsSlots::ElrsSlots() : _d(new Impl) {}
ElrsSlots::~ElrsSlots() = default;
void ElrsSlots::reset(double fs, double centre_hz) { _d->reset(fs, centre_hz); }
void ElrsSlots::gap(uint64_t lost, bool about) { _d->gap(lost, about); }
void ElrsSlots::yours(uint64_t uid) { _d->yours = uid; }
int ElrsSlots::follows() const { return _d->state == Impl::State::Follows ? _d->link : -1; }
ElrsSlots::Counts ElrsSlots::counts() const { return _d->counts; }
ElrsSlots::Hop ElrsSlots::hop(int later) const {
  const long h = 1 + later, s = h * _d->m->hop_every - _d->nonce % _d->m->hop_every; // (its first slot, from slot 0)
  const double begin = _d->at + static_cast<double>(s) * _d->period;
  return {_d->t_end - (static_cast<double>(_d->fed) - begin) / kFoldFs, _d->period / kFoldFs - _d->m->burst_s(), _d->channel(_d->orders[0], h)};
}
void ElrsSlots::feed(const cf *a, const cf *b, size_t n, double t_end, double utc_end, std::vector<Packet> &pk, int link) {
  _d->begins(n, utc_end), _d->take(a, b, n), _d->look(t_end, utc_end, pk, link);
}
void ElrsSlots::feed(const uint64_t *words, bool both, size_t n, double t_end, double utc_end, std::vector<Packet> &pk, int link) {
  _d->begins(n, utc_end), _d->take(words, both, n), _d->look(t_end, utc_end, pk, link);
}

} // namespace fpv
