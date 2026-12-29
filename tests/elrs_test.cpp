// SPDX-License-Identifier: GPL-2.0-only
// The ExpressLRS decoder (third_party/wsdr-studio/elrs.h): wsdr-studio's own tests of it (tests/test_core.cpp there), and
// of links with "wide" switches and of ExpressLRS 4 (test_elrs_family).
#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <random>
#include <set>
#include <string>
#include <vector>

#include "../third_party/wsdr-studio/elrs.h"
#include "elrs_burst.h"

static int g_fail = 0;
#define CHECK(c)                                                                                   \
  do {                                                                                             \
    if (!(c)) {                                                                                    \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);                                     \
      g_fail++;                                                                                    \
    }                                                                                              \
  } while (0)


// ExpressLRS (elrs.h): bytes <-> symbols, the CRC and its seed, and a made burst in noise back to its bytes
using studio::elrs::elrs_burst;

// b, a packet of 8 bytes, as m's rate sends it: an 8-channel rate's says the same in 13 (OTA_Packet8_s), and b becomes
// what comes back from that (its sticks have half the steps)
static std::vector<uint8_t> on_air(uint8_t b[studio::elrs::kBytes], const studio::elrs::Mode &m, uint16_t seed) {
  using namespace studio::elrs;
  std::vector<uint8_t> v(b, b + kBytes);
  if (m.bytes == kBytes)
    return v;
  v.assign(kFullBytes, 0);
  v[0] = static_cast<uint8_t>((b[0] & 3) | 5 << 3); // (some transmit power)
  if (packet_type(b) == kSticks) {
    int ch[4];
    sticks_of(b, ch);
    uint64_t w = 0;
    for (int c = 0; c < 4; c++)
      w |= static_cast<uint64_t>((ch[c] * (1811 - 172) / 1023 + 172 + 1) / 2) << (10 * c);
    for (int i = 0; i < 5; i++)
      v[static_cast<size_t>(1 + i)] = static_cast<uint8_t>(w >> (8 * i)), v[static_cast<size_t>(6 + i)] = static_cast<uint8_t>(17 * i);
    v[0] |= b[6] & 0x80;
  } else if (packet_type(b) == kSync) {
    std::copy(b + 1, b + 7, v.begin() + 1);
  } else if ((b[1] & 3) == 1) {
    v[0] = kTelemetry | 4;
    std::copy(b + 2, b + 6, v.begin() + 1);
  }
  const uint16_t c = crc16(v.data(), 11, static_cast<uint16_t>(seed | 0x8000)); // (its seed has 16 bits, of which 14 are kept)
  v[11] = static_cast<uint8_t>(c), v[12] = static_cast<uint8_t>(c >> 8);
  CHECK(from_full(v.data(), b) == seed);
  return v;
}

static void test_elrs() {
  using namespace studio::elrs;
  const auto uid = uid_of_phrase("test phrase");
  const uint8_t want[6] = {0x85, 0x4b, 0xb5, 0xa2, 0x68, 0xd7};
  CHECK(std::memcmp(uid.data(), want, 6) == 0);
  const uint16_t seed = uint16_t(((uid[4] << 8 | uid[5]) ^ 3) & 0x3FFF); // OTA version 3
  CHECK(mode_for(1000) == nullptr);
  for (const auto &[rate, ms] : std::map<int, double>{{50, 10.798}, {100, 7.605}, {150, 5.871}, {250, 3.300}, {333, 2.374}, {500, 1.507}}) { // (ExpressLRS's own times)
    const Mode *m = mode_for(rate);
    CHECK(m != nullptr);
    CHECK(std::abs(m->burst_s() - ms * 1e-3) < 0.03e-3);
    // sticks 532, 517, 1011, 513 and a switch byte, as a stick packet
    uint8_t b[kBytes] = {uint8_t(kSticks), 0, 0, 0, 0, 0, 0x45, 0};
    const int ch[4] = {532, 517, 1011, 513};
    uint64_t w = 0;
    for (int c = 0; c < 4; c++)
      w |= uint64_t(ch[c]) << (10 * c);
    for (int i = 0; i < 5; i++)
      b[1 + i] = uint8_t(w >> (8 * i));
    set_crc(b, seed);
    CHECK(seed_of(b) == seed);
    int ver = -1;
    CHECK(seed_matches(seed_of(b), "test phrase", &ver) && ver == 3);
    CHECK(!seed_matches(seed_of(b), "another phrase"));
    int got[4];
    sticks_of(b, got);
    CHECK(got[0] == 532 && got[1] == 517 && got[2] == 1011 && got[3] == 513);
    const std::vector<uint8_t> air = on_air(b, *m, seed);
    sticks_of(b, got);
    for (int c = 0; c < 4; c++)
      CHECK(std::abs(got[c] - ch[c]) <= 1);
    CHECK(b[6] >> 7 == 0 && seed_of(b) == seed);
    std::vector<int> syms;
    symbols_from_bytes(air.data(), *m, syms);
    CHECK(int(syms.size()) == m->payload_syms);
    uint8_t back[kFullBytes];
    const auto same = [&] { return std::memcmp(air.data(), back, air.size()) == 0; };
    int fixed = -1;
    CHECK(bytes_from_symbols(syms.data(), *m, back, &fixed) && fixed == 0 && same());
    auto bad = syms;
    const int n = 1 << m->sf, at = m->short_syms + 1; // a whole symbol
    bad[at] = (syms[at] + 1) % n; // one step off: one bit, corrected
    CHECK(m->code == 8 ? bytes_from_symbols(bad.data(), *m, back, &fixed) && fixed == 1 && same() : !bytes_from_symbols(bad.data(), *m, back));
    for (int i = 0; i < (m->bytes == kFullBytes ? 14 : 6); i++) // some symbols far off: not this packet any more
      bad[at + i] = (syms[at + i] + 3 + 5 * i) % n;
    CHECK(!bytes_from_symbols(bad.data(), *m, back) || !same());
    // a burst 7.4 MHz off the centre, its carrier 55 kHz off the channel, in noise 3 dB over it (in 40 MHz)
    Demod dm(*m, 40e6);
    auto x = elrs_burst(*m, syms, 40e6, 7.4e6 + 55e3, 1.0f, 7u + static_cast<uint32_t>(rate));
    std::vector<int> rx;
    Demod::Info info;
    CHECK(dm.run(x.data(), x.size(), 7.4e6, rx, &info));
    CHECK(rx == syms);
    CHECK(bytes_from_symbols(rx.data(), *m, back) && same());
    CHECK(std::abs(info.cfo_hz - 55e3) < 7e3); // a quarter of a bin: 0.8 kHz at SF8, 6.3 kHz at SF5
    CHECK(std::abs(info.first_sample - 0.4e-3 * 40e6) < 60); // where the preamble begins: 1.5 us
    for (const size_t head : {x.size() / 3, x.size() / 2, x.size() - 1}) { // the sync word looked for in the head first: the same to the bit
      Demod::Info part;
      std::vector<int> syms2;
      if (dm.run(x.data(), x.size(), 7.4e6, syms2, &part, head)) // (or not found in so little)
        CHECK(syms2 == rx && part.cfo_hz == info.cfo_hz && part.first_sample == info.first_sample && part.sharp == info.sharp);
      else
        CHECK(head < x.size() - 1);
    }
    // the same packet of a link whose UID ends in an even byte: every chirp mirrored
    x = elrs_burst(*m, syms, 40e6, -7.4e6 - 55e3, 1.0f, 9u + static_cast<uint32_t>(rate));
    for (auto &v : x)
      v = std::conj(v);
    CHECK(!info.mirrored);
    CHECK(dm.run(x.data(), x.size(), 7.4e6, rx, &info) && info.mirrored && rx == syms);
    CHECK(std::abs(info.cfo_hz - 55e3) < 7e3 && std::abs(info.first_sample - 0.4e-3 * 40e6) < 60);
    // wherever the burst begins against the buffer (a symbol in 64 steps), and with the carrier 140 kHz either way
    int good = 0;
    for (int k = 0; k < 64; k++) {
      x = elrs_burst(*m, syms, 40e6, -11.6e6 + (k % 2 ? 140e3 : -140e3), m->sf > 5 ? 1.0f : 0.7f, 100u + static_cast<uint32_t>(k),
                     0.3e-3 + k / 64.0 * m->symbol_s());
      good += dm.run(x.data(), x.size(), -11.6e6, rx) && rx == syms;
    }
    CHECK(good == 64);
    // the same mirrored, a sample at a time: at some places it looks like a burst of the usual way at first
    Demod slow(*m, 5e6);
    const int places = static_cast<int>(m->symbol_s() * 5e6), step = m->sf > 6 ? 5 : 1;
    good = 0;
    for (int k = 0; k < places; k += step) {
      x = elrs_burst(*m, syms, 5e6, -0.4e6, 0.02f, 200u + static_cast<uint32_t>(k), 0.3e-3 + k / 5e6);
      for (auto &v : x)
        v = std::conj(v);
      good += slow.run(x.data(), x.size(), 0.4e6, rx, &info) && info.mirrored && rx == syms;
    }
    CHECK(good == (places + step - 1) / step);
    // not the next channels: a strong burst 1 MHz and 2 MHz away, and none where nothing is
    for (double away : {1e6, -1e6, 2e6, -2e6, 10.8e6}) {
      x = elrs_burst(*m, syms, 40e6, 3.4e6 + away, 0.1f, 55);
      CHECK(!dm.run(x.data(), x.size(), 3.4e6, rx));
    }
    // a strong 20 MHz wide pulse over two payload symbols: what a Wi-Fi frame on top does
    x = elrs_burst(*m, syms, 40e6, 7.4e6, 0.3f, 77);
    {
      std::mt19937 rng(5);
      std::normal_distribution<float> g(0, 3.0f); // 20 dB over the burst
      const size_t from = static_cast<size_t>((0.4e-3 + (m->preamble + 4.25 + m->fine_syms + 9) * m->symbol_s()) * 40e6);
      for (size_t i = from; i < from + static_cast<size_t>(2 * m->symbol_s() * 40e6); i++)
        x[i] += std::complex<float>(g(rng), g(rng));
    }
    const bool hit = dm.run(x.data(), x.size(), 7.4e6, rx) && bytes_from_symbols(rx.data(), *m, back);
    uint8_t as[kBytes];
    CHECK(!hit || same() || (m->bytes == kFullBytes ? from_full(back, as) : seed_of(back)) != seed); // the bytes, or not this link's
  }
}

// The scanner (elrs.h): two made links hopping in one span, a 250 Hz one and a 50 Hz one, in noise and
// under a wideband burst
static void elrs_packet(uint8_t b[studio::elrs::kBytes], int type, const int ch[4], uint8_t sw, uint16_t seed) {
  using namespace studio::elrs;
  std::memset(b, 0, kBytes);
  b[0] = static_cast<uint8_t>(type);
  uint64_t w = 0;
  for (int c = 0; c < 4; c++)
    w |= static_cast<uint64_t>(ch[c]) << (10 * c);
  for (int i = 0; i < 5; i++)
    b[1 + i] = static_cast<uint8_t>(w >> (8 * i));
  b[6] = sw;
  set_crc(b, seed);
}

// The narrow spans: a link that stays on one channel, each packet found at once, whole and at its time, wherever it begins
static void test_elrs_narrow(double fs, int channels) {
  using namespace studio::elrs;
  const int ch[4] = {532, 517, 12, 513};
  uint8_t b[kBytes];
  elrs_packet(b, kSticks, ch, 0x85, 0x1234);
  std::vector<std::complex<float>> noise(8192);
  std::mt19937 rng(3);
  std::normal_distribution<float> g(0, 0.1f);
  for (auto &v : noise)
    v = {g(rng), g(rng)};
  for (int rate : {50, 100, 150, 250, 333, 500}) {
    const Mode &m = *mode_for(rate);
    elrs_packet(b, kSticks, ch, 0x85, 0x1234);
    std::vector<int> syms;
    symbols_from_bytes(on_air(b, m, 0x1234).data(), m, syms);
    Scanner sc;
    sc.reset(fs, 2442e6);
    CHECK(sc.channels() == channels);
    std::vector<studio::elrs::Packet> got;
    double t = 0;
    const auto nothing = [&](double secs) {
      for (const double end = t + secs; t < end;)
        t += static_cast<double>(noise.size()) / fs, sc.feed(noise.data(), noise.size(), t, 0, got);
    };
    for (size_t k = 0; k < 34; k++) {
      if (k == 17) // (a 50 Hz link can be on other channels this long)
        nothing(5);
      const double lead = m.burst_s() / 2 + static_cast<double>(k) / 32 * m.symbol_s(), at = t + lead;
      const auto x = elrs_burst(m, syms, fs, -0.6e6 + (k % 2 ? 100e3 : -100e3), 0.1f, 100u + static_cast<uint32_t>(k), lead);
      t += static_cast<double>(x.size()) / fs;
      sc.feed(x.data(), x.size(), t, 0, got);
      CHECK(got.size() == (k < 2 ? 0 : k - 1)); // (a link from its third packet)
      if (!got.empty())
        CHECK(got.back().mhz == 2441.4 && std::abs(got.back().t - at) < 2e-6 && std::memcmp(got.back().bytes, b, kBytes) == 0);
    }
    if (channels < 3) { // a burst on neither channel (2443.4 MHz, folded in): not one that was missed
      const auto x = elrs_burst(m, syms, fs, -1.1e6, 0.1f, 55, m.burst_s() / 2);
      t += static_cast<double>(x.size()) / fs;
      sc.feed(x.data(), x.size(), t, 0, got);
      nothing(0.1);
      CHECK(got.size() == 32 && sc.missed(rate) == 2); // (the link's first two)
    }
  }
}

// A burst read while it comes in: go_on() comes to what run() does, whatever the steps, and as soon as it is all there
static void test_elrs_steps() {
  using namespace studio::elrs;
  using Step = Demod::Step;
  std::mt19937 rng(17);
  for (const double fs : {5e6, 20e6})
    for (const int rate : {50, 100, 150, 250, 333, 500}) {
      const Mode &m = *mode_for(rate);
      Demod whole(m, fs), steps(m, fs); // (both kept: what one burst leaves behind must not matter to the next)
      for (int k = 0; k < 24; k++) {
        const bool mirrored = k & 1;
        std::vector<int> syms(static_cast<size_t>(m.payload_syms)), a, b;
        for (int &s : syms)
          s = static_cast<int>(rng() % (1u << m.sf));
        const float noise = (k % 3 == 2 ? 2.2f : 0.3f) * static_cast<float>(std::sqrt(fs / 5e6)); // (some too weak to be read each time)
        const double lead = 0.3e-3 + k / 24.0 * m.symbol_s(), f = mirrored ? -0.43e6 : 0.43e6;
        auto x = elrs_burst(m, syms, fs, f, noise, 300u + static_cast<uint32_t>(k), lead);
        if (mirrored)
          for (auto &v : x)
            v = std::conj(v);
        const size_t end = x.size() - static_cast<size_t>(0.3e-3 * fs); // the last symbol's
        if (k % 8 == 6)
          x.resize(x.size() * 3 / 4); // cut
        const size_t n = x.size(), head = static_cast<size_t>((m.preamble + 5) * m.symbol_s() * fs + 2 * lead * fs);
        if (k % 4 == 3) { // one given up half way
          steps.open(n, 0.4e6, head, mirrored ? Demod::Way::Usual : Demod::Way::Mirrored);
          steps.go_on(x.data(), n / 2, b);
        }
        Demod::Info ia, ib;
        const bool read = whole.run(x.data(), n, 0.4e6, a, &ia, head);
        if (k % 8 != 6 && k % 3 != 2)
          CHECK(read && a == syms);
        if (k % 8 == 6)
          CHECK(!read);
        Demod fresh(m, fs); // (nothing before it: what is left of another burst would be the same in the two above)
        Demod::Info in;
        std::vector<int> c;
        CHECK(fresh.run(x.data(), n, 0.4e6, c, &in, head) == read && (!read || (a == c && in.first_sample == ia.first_sample && in.sharp == ia.sharp)));
        for (const size_t by : {size_t{1000}, size_t{8192}, n / 2 + 1, n}) {
          if (k % 6 == 5) // two antennas before it
            steps.run(x.data(), x.data(), 1, n, 0.4e6, b);
          steps.open(n, 0.4e6, head, k % 5 == 4 ? Demod::Way::Any : mirrored ? Demod::Way::Mirrored : Demod::Way::Usual);
          Step s = Step::More;
          size_t have = 0;
          while (s == Step::More && have < n) {
            have = std::min(n, have + by);
            const std::vector<std::complex<float>> there(x.begin(), x.begin() + static_cast<long>(have)); // (no more than that: for -fsanitize=address)
            s = steps.go_on(there.data(), have == n ? n + 5000 : have, b, &ib); // (it takes no more than there are to be)
            if (s == Step::More && have < n)
              CHECK(steps.go_on(there.data(), have, b, &ib) == Step::More); // nothing new
          }
          CHECK(s != Step::More); // all of it was there
          CHECK((s == Step::Read) == read);
          if (read && s == Step::Read) {
            CHECK(a == b && ia.first_sample == ib.first_sample && ia.cfo_hz == ib.cfo_hz && ia.sharp == ib.sharp && ia.mirrored == ib.mirrored);
            CHECK(have <= end + by + static_cast<size_t>(20e-6 * fs)); // right after its last symbol
          }
        }
      }
    }
}

// A strong burst, its samples given from every place within a symbol on
static void test_elrs_starts() {
  using namespace studio::elrs;
  const int ch[4] = {532, 517, 12, 513};
  uint8_t b[kBytes], r[kBytes];
  elrs_packet(b, kSticks, ch, 0x85, 0x1234);
  const Mode &m = *mode_for(250);
  std::vector<int> syms, back;
  symbols_from_bytes(b, m, syms);
  const double fs = 40e6;
  const auto x = elrs_burst(m, syms, fs, 0, 0.01f, 9, 0.15e-3);
  Demod d(m, fs);
  int bad = 0;
  for (size_t k = 0; k < static_cast<size_t>(m.symbol_s() * fs); k++)
    bad += !(d.run(x.data() + k, x.size() - k, 0, back, nullptr) && bytes_from_symbols(back.data(), m, r) && !std::memcmp(r, b, kBytes));
  CHECK(bad == 0);
}

static void test_elrs_scanner(double fs, double centre, int channels) {
  using namespace studio::elrs;
  const double secs = 0.45;
  std::vector<std::complex<float>> x(static_cast<size_t>(secs * fs));
  {
    std::mt19937 rng(3);
    const float per = static_cast<float>(std::sqrt(fs / 40e6)); // (the same noise in a channel at any rate)
    std::normal_distribution<float> g(0, 0.2f * per); // a burst of amplitude 1: 28 dB over the noise in its channel
    for (auto &v : x)
      v = {g(rng), g(rng)};
    // a burst over the whole span, 10 dB over a link's bursts, for 3 ms (a Wi-Fi frame: what is under it is lost)
    std::normal_distribution<float> wide(0, 2.2f * per);
    for (size_t i = static_cast<size_t>(0.2 * fs); i < static_cast<size_t>(0.203 * fs); i++)
      x[i] += std::complex<float>(wide(rng), wide(rng));
  }
  struct Sent {
    double t, mhz;
    int rate, type, ch3;
  };
  std::vector<Sent> sent;
  const int sticks[4] = {532, 517, 12, 513};
  const uint16_t seedA = 0x1234, seedB = 0x0abc;
  std::mt19937 hop(11);
  const auto link = [&](int rate, uint16_t seed, double t0, float amp) {
    const Mode &m = *mode_for(rate);
    double mhz = 0;
    for (int k = 0; t0 + k / static_cast<double>(rate) + m.burst_s() + 1e-3 < secs; k++) {
      if (k % m.hop_every == 0)
        mhz = 2400.4 + static_cast<int>(hop() % 80); // (at 40 MHz about half of them outside this span)
      const double t = t0 + k / static_cast<double>(rate), off = mhz * 1e6 - centre;
      if (std::abs(off) > fs / 2 - 1e6)
        continue;
      const int type = k % 4 == 3 ? kTelemetry : kSticks;
      int ch[4] = {sticks[0], sticks[1], 12 + k, sticks[3]}; // (the throttle counts the packets)
      uint8_t b[kBytes];
      elrs_packet(b, type, ch, static_cast<uint8_t>(0x80 | (k % 7) << 3 | 5), seed);
      std::vector<int> syms;
      symbols_from_bytes(b, m, syms);
      const auto y = elrs_burst(m, syms, fs, off + 40e3, 0, 1, 0);
      const size_t at = static_cast<size_t>(t * fs);
      const float a = type == kTelemetry ? amp * 0.5f : amp; // the receiver is further away
      for (size_t i = 0; i < y.size() && at + i < x.size(); i++)
        x[at + i] += a * y[i];
      sent.push_back({t, mhz, rate, type, ch[2]});
    }
  };
  link(250, seedA, 0.0101, 1.0f);
  link(50, seedB, 0.0123, 0.7f);
  Scanner sc;
  sc.reset(fs, centre);
  CHECK(sc.channels() == channels);
  std::vector<studio::elrs::Packet> got;
  for (size_t i = 0; i < x.size(); i += 8192) {
    const size_t n = std::min<size_t>(8192, x.size() - i);
    sc.feed(x.data() + i, n, static_cast<double>(i + n) / fs, 1000 + static_cast<double>(i + n) / fs, got);
  }
  int nA = 0, nB = 0, sentA = 0, sentB = 0, wrong = 0;
  for (const Sent &s : sent)
    (s.rate == 250 ? sentA : sentB)++;
  for (const studio::elrs::Packet &p : got) {
    const Sent *s = nullptr;
    for (const Sent &q : sent)
      if (std::abs(q.t - p.t) < 60e-6 && std::abs(q.mhz - p.mhz) < 0.01)
        s = &q;
    int ch[4];
    sticks_of(p.bytes, ch);
    const bool ok = s && p.rate_hz == s->rate && p.seed == (s->rate == 250 ? seedA : seedB) && packet_type(p.bytes) == s->type &&
                    ch[2] == s->ch3 && std::abs(p.t_utc - 1000 - p.t) < 1e-9 && std::abs(p.dur_us - mode_for(s->rate)->burst_s() * 1e6) < 80;
    if (!ok)
      wrong++;
    else
      (s->rate == 250 ? nA : nB)++;
    if (ok && s->type == kSticks)
      CHECK(p.db > 24 && p.db < 32);
  }
  CHECK(wrong == 0);
  // all of them but each link's first two (a link from its third packet), what the wide burst and the other
  // link's bursts on the same or the next channel cover, and what starts before the floors have settled
  CHECK(sentA > 40 && nA >= sentA - 8);
  CHECK(sentB > 8 && nB >= sentB - (channels > 40 ? 4 : 3));
  CHECK(sc.missed(250) >= 2 && sc.missed(250) <= 10 && sc.missed(50) >= 2 && sc.missed(50) <= 5 && sc.missed(150) == 0);
  // a hole in the samples: the links stay known, the next packet counts at once
  {
    const uint64_t before = sc.missed(250);
    sc.gap();
    std::vector<studio::elrs::Packet> more;
    const size_t from = static_cast<size_t>(0.25 * fs) + 5;
    for (size_t i = from; i < from + static_cast<size_t>(0.1 * fs); i += 8192)
      sc.feed(x.data() + i, 8192, static_cast<double>(i + 8192) / fs, 0, more);
    int a = 0;
    for (const auto &p : more)
      a += p.seed == seedA;
    int in = 0;
    for (const Sent &q : sent)
      in += q.rate == 250 && q.t > 0.251 && q.t < 0.345;
    CHECK(in >= 6 && a >= in - 1 && sc.missed(250) <= before + 2);
  }
  Scanner two;
  two.reset(40e6, 2422e6);
  const int lower = two.channels();
  two.reset(40e6, 2462e6);
  CHECK(lower == 40 && two.channels() == 38); // 2402.4 .. 2441.4 and 2442.4 .. 2479.4: 78 of the 80
  // 20 MS/s, and a span with no channel of the band in it
  sc.reset(20e6, 2440e6);
  CHECK(sc.channels() == 20);
  sc.reset(40e6, 5190e6);
  CHECK(sc.channels() == 0);
}

// Links whose packets each read as another seed: version 3 with "wide" switches, version 4. Made from the transmitter's side:
// a counter, a hop each hop_every packets, the receiver's answers in every 8th place, a sync packet in the middle of it.
// Version 3's are all there from the first packets on, version 4's from the sync packet on, as this link's and as what they
// are (of version 4's even places only the receiver's); never one of a link nobody sent
static void test_elrs_family(int rate, int ota, bool sync_right, bool hybrid = false) {
  using namespace studio::elrs;
  const Mode &m = *mode_for(rate);
  const double fs = 10e6, centre = 2441e6;
  const auto uid = uid_of_phrase("test phrase");
  const uint16_t seed = uint16_t((uid[4] << 8 | uid[5]) & 0x3FFF) ^ uint16_t(ota == 3 ? 3 : 4 << 8);
  const int total = 60, sync_at = 21, first = 250; // (the counter goes round its 8 bits on the way)
  std::vector<std::complex<float>> x(static_cast<size_t>((total + 1.0) / rate * fs));
  std::mt19937 rng(17), hop(5);
  std::normal_distribution<float> g(0, 0.1f);
  for (auto &v : x)
    v = {g(rng), g(rng)};
  struct Sent {
    double t;
    int type, ch3;
  };
  std::vector<Sent> sent;
  double mhz = 0;
  for (int k = 0; k < total; k++) {
    const int counter = (first + k) & 0xFF, place = counter % m.hop_every;
    if (k == 0 || place == 0)
      mhz = 2436.4 + static_cast<int>(hop() % 10);
    const int type = k == sync_at ? kSync : counter % 8 == 0 ? kTelemetry : kSticks, ch[4] = {532, 517, 100 + k, 513};
    uint16_t as = seed;
    if (ota == 3)
      as ^= hybrid ? (k == 31 ? 0x300 : 0) : type == kSticks ? static_cast<uint16_t>((place + 1) << 8) : 0; // (hybrid: one decoded wrong)
    else
      as ^= type == kSync ? 0 : static_cast<uint16_t>(counter);
    uint8_t b[kBytes];
    elrs_packet(b, ota == 4 && type == kTelemetry ? k % 2 : type, ch, 0x85, as);
    if (type == kSync) {
      const uint8_t flags = static_cast<uint8_t>(5 << 1); // ("wide", 1 answer in 8)
      const uint8_t body[6] = {40, static_cast<uint8_t>(counter), ota == 3 ? flags : uint8_t(6), ota == 3 ? uid[3] : flags, uid[4],
                               static_cast<uint8_t>(uid[5] ^ (sync_right ? 0x15 : 0x80))}; // (0x15: a model match)
      std::memcpy(b + 1, body, 6);
      set_crc(b, as);
    }
    std::vector<int> syms;
    symbols_from_bytes(b, m, syms);
    const double t = 1e-3 + static_cast<double>(k) / rate;
    const auto y = elrs_burst(m, syms, fs, mhz * 1e6 - centre - 30e3, 0, 1, 0);
    const size_t at = static_cast<size_t>(t * fs);
    for (size_t i = 0; i < y.size() && at + i < x.size(); i++)
      x[at + i] += y[i];
    sent.push_back({t, type, ch[2]});
  }
  Scanner sc;
  sc.reset(fs, centre);
  std::vector<studio::elrs::Packet> got;
  for (size_t i = 0; i < x.size(); i += 8192) {
    const size_t n = std::min<size_t>(8192, x.size() - i);
    sc.feed(x.data() + i, n, static_cast<double>(i + n) / fs, static_cast<double>(i + n) / fs, got);
  }
  int right = 0, wrong = 0;
  for (const studio::elrs::Packet &p : got) {
    const Sent *s = nullptr;
    for (const Sent &q : sent)
      if (std::abs(q.t - p.t) < 60e-6)
        s = &q;
    int c[4];
    sticks_of(p.bytes, c);
    const bool even = s && ota == 4 && s->type == kSticks && (first + (s - sent.data())) % 2 == 0;
    if (!s || (ota == 4 && s < &sent[sync_at]) || p.seed != seed || (p.ota != ota && !(hybrid && !p.ota)) || p.type != (even ? kData : s->type) || (p.type == kSticks && c[2] != s->ch3))
      wrong++;
    else
      right++;
  }
  CHECK(wrong == 0);
  CHECK(ota == 3 ? right >= total - 7 : sync_right ? right >= total - sync_at - 3 : right == 0);
  int v = 0;
  CHECK(seed_matches(seed, "test phrase", &v) && v == ota && !seed_matches(seed, "another phrase"));
}

// One link with "wide" switches in a folded band (5 MS/s: channels 5 MHz apart lie on each other), at 50 Hz and then at 150: two packets of
// neighbouring hops often come on one channel there, which are no pair of one hop. All are of the one link, and none is lost to another
static void test_elrs_wide_folded() {
  using namespace studio::elrs;
  const double fs = 5e6, centre = 2442.5e6;
  const auto uid = uid_of_phrase("test phrase");
  const uint16_t seed = uint16_t((uid[4] << 8 | uid[5]) & 0x3FFF) ^ 3;
  std::mt19937 rng(23), hop(5);
  std::normal_distribution<float> g(0, 0.1f);
  Scanner sc;
  sc.reset(fs, centre);
  std::vector<studio::elrs::Packet> got;
  uint64_t fed = 0;
  int sent = 0;
  for (const int rate : {50, 150}) {
    const Mode &m = *mode_for(rate);
    const int total = rate == 50 ? 240 : 150;
    std::vector<std::complex<float>> x(static_cast<size_t>((total + 1.0) / rate * fs) / 8192 * 8192);
    for (auto &v : x)
      v = {g(rng), g(rng)};
    double mhz = 0;
    for (int k = 0; k < total; k++) {
      const int place = k % m.hop_every, type = k % 40 == 1 ? kSync : kSticks, ch[4] = {532, 517, 100 + k, 513};
      if (place == 0)
        mhz = 2400.4 + static_cast<int>(hop() % 80);
      if (k % 4 == 0) // (its receiver's place: silent)
        continue;
      uint8_t b[kBytes];
      elrs_packet(b, type, ch, 0x85, type == kSync ? seed : static_cast<uint16_t>(seed ^ (place + 1) << 8));
      if (type == kSync) {
        const uint8_t body[6] = {40, static_cast<uint8_t>(k), 6 << 1, uid[3], uid[4], uid[5]};
        std::memcpy(b + 1, body, 6);
        set_crc(b, seed);
      }
      std::vector<int> syms;
      symbols_from_bytes(b, m, syms);
      const auto y = elrs_burst(m, syms, fs, mhz * 1e6 - centre - 30e3, 0, 1, 0);
      const size_t at = static_cast<size_t>((1e-3 + static_cast<double>(k) / rate) * fs);
      for (size_t i = 0; i < y.size() && at + i < x.size(); i++)
        x[at + i] += y[i];
      sent++;
    }
    for (size_t i = 0; i < x.size(); i += 8192) {
      fed += 8192;
      sc.feed(x.data() + i, 8192, static_cast<double>(fed) / fs, static_cast<double>(fed) / fs, got);
    }
  }
  const auto others = std::count_if(got.begin(), got.end(), [&](const studio::elrs::Packet &p) { return p.seed != seed; });
  std::printf("wide switches, folded, 50 and then 150 Hz: %zu of %d packets, %d of them said to be another link's\n", got.size(), sent, static_cast<int>(others));
  CHECK(others == 0);
  CHECK(static_cast<int>(got.size()) > sent * 9 / 10);
}

namespace studio {
std::mutex &fftw_plan_mutex() { // (in fpvnow: src/elrs_links.cpp)
  static std::mutex m;
  return m;
}
} // namespace studio

// Bursts as long as a 333 or 500 Hz packet that are none (Wi-Fi's), before a link comes up and all the while it is there: the
// scanner then looks at some of them only, and the link is still found soon and loses nothing once it is
static void test_elrs_among_others(int rate) {
  using namespace studio::elrs;
  const Mode &m = *mode_for(rate);
  const double fs = 10e6, centre = 2441e6;
  const int alone = 150, packets = 120; // (the others before the link starts; the link's)
  const double t0 = 0.3, secs = t0 + (packets + 1.0) / rate;
  std::vector<std::complex<float>> x(static_cast<size_t>(secs * fs));
  std::mt19937 rng(23);
  std::normal_distribution<float> g(0, 0.1f);
  for (auto &v : x)
    v = {g(rng), g(rng)};
  // the others: noise 0.6 MHz wide on the channels 2436.4 .. 2439.4, about 500 a second at uneven times
  std::uniform_real_distribution<double> u(0, 1);
  int others = 0;
  double free_at[4] = {0, 0, 0, 0};
  for (double t = 5e-3; t + 3e-3 < secs; t += 1e-3 + 2e-3 * u(rng)) {
    const int c = static_cast<int>(u(rng) * 4);
    if (t < free_at[c])
      continue;
    const double off = (2436.4 + c) * 1e6 - centre;
    std::complex<float> y{};
    const size_t from = static_cast<size_t>(t * fs), n = static_cast<size_t>(m.burst_s() * fs);
    for (size_t i = 0; i < n && from + i < x.size(); i++) {
      y += 0.17f * (std::complex<float>(g(rng), g(rng)) * 30.f - y);
      x[from + i] += y * std::complex<float>(std::polar(1.0, 2 * 3.14159265358979 * off * static_cast<double>(i) / fs));
    }
    free_at[c] = t + m.burst_s() + 1e-3, others += t < t0;
  }
  CHECK(others > alone / 2);
  const int ch[4] = {532, 517, 12, 513};
  uint8_t b[kBytes];
  elrs_packet(b, kSticks, ch, 0x85, 0x1234);
  std::vector<int> syms;
  symbols_from_bytes(on_air(b, m, 0x1234).data(), m, syms);
  const auto y = elrs_burst(m, syms, fs, 2443.4e6 - centre, 0, 1, 0);
  for (int k = 0; k < packets; k++) {
    const size_t at = static_cast<size_t>((t0 + static_cast<double>(k) / rate) * fs);
    for (size_t i = 0; i < y.size() && at + i < x.size(); i++)
      x[at + i] += y[i];
  }
  Scanner sc;
  sc.reset(fs, centre);
  std::vector<studio::elrs::Packet> got;
  uint64_t before = 0;
  for (size_t i = 0; i + 8192 <= x.size(); i += 8192) {
    sc.feed(&x[i], 8192, static_cast<double>(i + 8192) / fs, 0, got);
    if (static_cast<double>(i) / fs < t0)
      before = sc.missed(rate);
  }
  int wrong = 0;
  for (const auto &p : got)
    wrong += p.seed != 0x1234 || p.rate_hz != rate || p.mhz != 2443.4;
  CHECK(before > 60 && wrong == 0); // (enough of them were taken for possible packets that it looks at one in 4)
  CHECK(!got.empty() && got.front().t < t0 + 12.0 / rate);
  CHECK(static_cast<int>(got.size()) >= packets - 12);
  if (g_fail)
    std::printf("among others, %d Hz: %d others, %d missed before, first after %.1f packets, %zu of %d, %d wrong\n", rate, others, static_cast<int>(before),
                got.empty() ? -1 : (got.front().t - t0) * rate, got.size(), packets, wrong);
}

// A transmitter close by is heard on another channel too, weaker: the copy may seem to begin a little before the packet itself, and
// costs none of the link's
static void test_elrs_copy() {
  using namespace studio::elrs;
  const double fs = 20e6;
  const Mode &m = *mode_for(250);
  const int packets = 200;
  for (const double copy : {0.1, 0.056, 0.03, 0.018}) {
    std::mt19937 rng(3);
    std::normal_distribution<float> noise(0, 0.02f);
    std::vector<std::complex<float>> x(static_cast<size_t>((packets + 2) / 250. * fs));
    for (auto &v : x)
      v = {noise(rng), noise(rng)};
    for (int k = 0; k < packets; k++) {
      const int ch[4] = {512, 512, k, 512};
      uint8_t b[kBytes];
      elrs_packet(b, kSticks, ch, 0, 0x1234);
      std::vector<int> syms;
      symbols_from_bytes(b, m, syms);
      const double off = ((k / 4 * 7) % 12 - 6) * 1e6 + 0.4e6; // (it hops)
      for (const double a : {1.0, copy}) {
        const auto y = elrs_burst(m, syms, fs, off + (a < 1 ? 3e6 : 0), 0, 1, 0);
        const size_t at = static_cast<size_t>((1e-3 + k / 250.) * fs);
        for (size_t i = 0; i < y.size() && at + i < x.size(); i++)
          x[at + i] += static_cast<float>(a) * y[i];
      }
    }
    Scanner sc;
    sc.reset(fs, 2441e6);
    std::vector<Packet> got;
    for (size_t i = 0; i + 8192 <= x.size(); i += 8192)
      sc.feed(&x[i], 8192, static_cast<double>(i + 8192) / fs, 0, got);
    std::set<int> heard;
    for (const Packet &p : got) {
      int ch[4];
      sticks_of(p.bytes, ch);
      heard.insert(ch[2]);
    }
    CHECK(heard.size() >= packets - 4 && sc.missed(250) <= 4);
  }
}

// A link that fades: 1 s well heard, then at `db` over the noise in its channel. It is followed there, also over a hole in the
// samples whose length is known, and nothing is made of the noise alone. Every 4th packet is its receiver's, which begins
// 0.22 ms early (as measured); none counts twice. two: with a second antenna, whose noise is another and 4 dB louder
static void test_elrs_fades(int rate, double db, double least, bool two = false) {
  using namespace studio::elrs;
  const Mode &m = *mode_for(rate);
  const double fs = 10e6, centre = 2441e6, slot = m.slot_us * 1e-6 * (1 + 15e-6), near = 1.0, secs = rate == 50 ? 5 : 3.5;
  const size_t hole = static_cast<size_t>(2.2 * fs) / 8192 * 8192, lost = 8192 * 40;
  std::vector<std::complex<float>> x(static_cast<size_t>(secs * fs));
  std::mt19937 rng(31);
  std::normal_distribution<float> g(0, static_cast<float>(std::sqrt(fs / (2 * kBw))));
  for (auto &v : x)
    v = {g(rng), g(rng)};
  std::vector<std::complex<float>> z(two ? x.size() : 0);
  for (auto &v : z)
    v = {g(rng), g(rng)};
  struct Sent {
    double t;
    uint8_t b[kBytes];
    bool got = false;
  };
  std::vector<Sent> sent;
  double mhz = 0;
  for (int k = 0; 3e-3 + (k + 1) * slot < secs - 0.5; k++) { // (its last half second: noise)
    if (k % m.hop_every == 0)
      mhz = 2436.4 + static_cast<int>(rng() % 10);
    const bool answer = k % 4 == 2;
    const double t = 3e-3 + k * slot - (answer ? 0.22e-3 : 0);
    const bool far = t > near;
    const int ch[4] = {static_cast<int>(rng() % 1024), 517, k % 1024, 513};
    Sent s{t, {}};
    elrs_packet(s.b, answer ? kTelemetry : kSticks, ch, 0x85, 0x1234);
    std::vector<int> syms;
    symbols_from_bytes(on_air(s.b, m, 0x1234).data(), m, syms);
    const auto y = elrs_burst(m, syms, fs, mhz * 1e6 - centre + 20e3, 0, 1, 0);
    const size_t at = static_cast<size_t>(t * fs);
    const float a = static_cast<float>(std::pow(10, (far ? db : 20) / 20));
    for (size_t i = 0; i < y.size() && at + i < x.size(); i++)
      x[at + i] += a * y[i];
    for (size_t i = 0; two && i < y.size() && at + i < x.size(); i++)
      z[at + i] += a * y[i] * std::complex<float>(0, 1);
    if (far && t < near + slot)
      continue; // (its beginning lies in the first second)
    if (far && (at + y.size() + 4096 < hole || at > hole + lost + 4096))
      sent.push_back(s);
  }
  for (auto &v : z)
    v *= 1.6f;
  Scanner sc;
  sc.reset(fs, centre);
  std::vector<studio::elrs::Packet> got;
  for (size_t i = 0; i + 8192 <= x.size(); i += 8192) {
    if (i == hole)
      sc.gap(lost), i += lost;
    sc.feed(&x[i], 8192, static_cast<double>(i + 8192) / fs, 0, got, two ? &z[i] : nullptr);
  }
  int right = 0, wrong = 0;
  double last = 0;
  for (const auto &p : got) {
    if (p.t < near + slot)
      continue;
    Sent *s = nullptr;
    for (Sent &q : sent)
      if (std::abs(q.t - p.t) < 60e-6 && !q.got && p.type == packet_type(q.b) && (m.bytes == kFullBytes || !std::memcmp(q.b, p.bytes, kBytes)))
        s = &q;
    if (s)
      s->got = true;
    right += s != nullptr, wrong += !s, last = std::max(last, p.t);
    CHECK(p.seed == 0x1234 && p.rate_hz == rate && std::abs(p.db - db) < 5);
  }
  CHECK(wrong == 0 && right >= least * static_cast<double>(sent.size()) && last > static_cast<double>(hole + lost) / fs);
  if (g_fail)
    std::printf("fades, %d Hz at %.0f dB: %d of %zu, %d wrong\n", rate, db, right, sent.size(), wrong);
}

// Bursts of `us`, `every` ms, some of them on a channel before the next: a link at a rate that is not read, or something else
static bool unread(double us, double every, int hop_every, int channels, double db, double secs = 3.2) {
  using namespace studio::elrs;
  const double fs = 20e6, centre = 2441e6;
  Scanner sc;
  sc.reset(fs, centre);
  std::mt19937 rng(41);
  std::normal_distribution<float> g(0, static_cast<float>(std::sqrt(fs / (2 * kBw))));
  std::vector<std::complex<float>> x(8192), noise(1 << 20); // (made once: most of this test's time otherwise)
  for (auto &v : noise)
    v = {g(rng), g(rng)};
  std::vector<studio::elrs::Packet> got;
  const float a = static_cast<float>(std::pow(10, db / 20));
  double t = 1e-3, off = 0, ph = 0, way = 1;
  long k = 0, chip = -1;
  for (size_t at = 0; static_cast<double>(at) < secs * fs; at += x.size()) {
    const size_t from = rng() % (noise.size() - x.size());
    for (size_t i = 0; i < x.size(); i++) {
      const double now = static_cast<double>(at + i) / fs;
      x[i] = noise[from + i];
      if (now >= t + every * 1e-3)
        t += every * 1e-3, k++, chip = -1;
      if (now < t || now >= t + us * 1e-6)
        continue;
      if (chip < 0 && k % hop_every == 0)
        off = (static_cast<int>(rng() % static_cast<unsigned>(channels)) - channels / 2) * 1e6 + 0.4e6;
      if (const long c = static_cast<long>((now - t) * 650e3); c != chip)
        chip = c, way = rng() % 2 ? 1 : -1;
      if (std::abs(off) > 9.5e6)
        continue; // (outside the span)
      ph += 2 * M_PI * (off + way * 162.5e3) / fs;
      x[i] += a * std::complex<float>(static_cast<float>(std::cos(ph)), static_cast<float>(std::sin(ph)));
    }
    sc.feed(x.data(), x.size(), static_cast<double>(at + x.size()) / fs, 0, got);
  }
  CHECK(got.empty());
  return sc.unread();
}
static void test_elrs_unread() {
  CHECK(!unread(430, 5, 1, 37, 30)); // Bluetooth LE audio, its 200 bursts a second on a beat that fits
  CHECK(unread(389, 1, 2, 40, 14) && unread(389, 2, 2, 40, 14) && unread(389, 1, 4, 80, 30)); // F1000, F500; in a quarter of the band
  CHECK(!unread(389, 1, 2, 40, -20));                                                     // noise alone
  CHECK(!unread(366, 1.25, 1, 78, 30) && !unread(366, 0.625, 1, 78, 30));                  // Bluetooth's slots
  CHECK(!unread(389, 1, 1000000, 40, 30) && !unread(300, 8, 1, 40, 30));                   // it stays on a channel; too few
}

// A link at 250 Hz that is well heard, then 3 dB over the noise from 1.2 to 2.4 s, then well heard again; each case once went wrong
enum class Followed {
  Version4,   // its counter goes by the packets' times
  Quiet,      // its receiver answers every 2nd packet, and no more from 1.2 s on: those places are its sticks' then
  Tail,       // something narrow on its channel right after each packet: the run ends late, and follow() has the packet before
  Zeros,      // the samples begin with 2 ms of nothing
  Away,       // not heard at all from 1.2 to 1.8 s, and its clock 90 ppm off
  Restart,    // from 1.2 s on its receiver answers in other places than before (the transmitter began anew)
  Mirrored,   // its chirps the other way: a UID that ends in an even byte
  Cut,        // strong, but a wide burst lies over the preamble of every other packet from 1.2 s on
  Broken,     // at 8 dB, where a packet stands out by itself, but in pieces
};
static void test_elrs_followed(Followed what) {
  using namespace studio::elrs;
  const Mode &m = *mode_for(250);
  const bool v4 = what == Followed::Version4;
  const double fs = 5e6, centre = 2441e6, slot = 4e-3 * (1 + (what == Followed::Away ? 90e-6 : 15e-6)), secs = 3.2;
  const auto uid = uid_of_phrase("test phrase");
  const uint16_t seed = uint16_t((uid[4] << 8 | uid[5]) & 0x3FFF) ^ uint16_t(v4 ? 4 << 8 : 3);
  std::vector<std::complex<float>> x(static_cast<size_t>(secs * fs));
  std::mt19937 rng(37);
  std::normal_distribution<float> g(0, static_cast<float>(std::sqrt(fs / (2 * kBw))));
  for (auto &v : x)
    v = {g(rng), g(rng)};
  struct Sent {
    double t;
    int got = 0;
  };
  std::vector<Sent> sent;
  double mhz = 0;
  for (int k = 0; 3e-3 + (k + 1) * slot < secs; k++) {
    if (k % m.hop_every == 0)
      mhz = 2439.4 + static_cast<int>(rng() % 4);
    const double begins = 3e-3 + k * slot;
    const bool far = begins > 1.2 && begins < 2.4, sync = v4 && k == 21;
    const bool answer = what == Followed::Quiet ? k % 2 == 0 && begins < 1.2 : what == Followed::Restart ? k % 4 == (begins < 1.2 ? 0 : 1) : k % 8 == 0;
    const double t = begins - (answer ? 0.22e-3 : 0);
    const int ch[4] = {static_cast<int>(rng() % 1024), 517, k % 1024, 513};
    const uint16_t as = v4 && !sync ? seed ^ static_cast<uint16_t>(k & 0xFF) : seed;
    uint8_t b[kBytes];
    elrs_packet(b, sync ? kSync : !answer ? kSticks : v4 ? 0 : kTelemetry, ch, 0x85, as);
    if (sync) {
      const uint8_t body[6] = {40, static_cast<uint8_t>(k), 6, 5 << 1, uid[4], uid[5]}; // (5: 1 answer in 8)
      std::memcpy(b + 1, body, 6), set_crc(b, as);
    }
    std::vector<int> syms;
    symbols_from_bytes(b, m, syms);
    const bool mirrored = what == Followed::Mirrored;
    auto y = elrs_burst(m, syms, fs, (mirrored ? -1 : 1) * (mhz * 1e6 - centre + 20e3), 0, 1, 0);
    for (auto &v : y)
      v = mirrored ? std::conj(v) : v;
    const size_t at = static_cast<size_t>(t * fs), end = at + static_cast<size_t>(m.burst_s() * fs);
    const float a = !far || what == Followed::Cut ? 10.f : what == Followed::Away && begins < 1.8 ? 0.f : what == Followed::Broken ? 2.51f : 1.41f;
    for (size_t i = 0; i < y.size() && at + i < x.size(); i++)
      x[at + i] += a * y[i];
    std::complex<float> n{};
    for (size_t i = end; what == Followed::Tail && i < end + static_cast<size_t>(0.3e-3 * fs) && i < x.size(); i++) {
      n += 0.2f * (std::complex<float>(g(rng), g(rng)) - n);
      x[i] += 4 * a * n * std::complex<float>(std::polar(1.0, 2 * M_PI * (mhz * 1e6 - centre) * static_cast<double>(i) / fs));
    }
    if (what == Followed::Cut && begins > 1.2 && k % 2) // the packet stands out by itself only after it, too short for one
      for (size_t i = at + static_cast<size_t>(0.2e-3 * fs); i < at + static_cast<size_t>(0.6e-3 * fs) && i < x.size(); i++)
        x[i] += 30.f * std::complex<float>(g(rng), g(rng));
    sent.push_back({t});
  }
  if (what == Followed::Zeros)
    std::fill_n(x.begin(), static_cast<size_t>(2e-3 * fs), std::complex<float>{});
  Scanner sc;
  sc.reset(fs, centre);
  std::vector<studio::elrs::Packet> got;
  for (size_t i = 0; i + 8192 <= x.size(); i += 8192)
    sc.feed(&x[i], 8192, static_cast<double>(i + 8192) / fs, 1.8e9, got);
  int wrong = 0, twice = 0, n[3] = {0}, of[3] = {0};
  for (const auto &p : got) {
    const auto s = std::find_if(sent.begin(), sent.end(), [&](const Sent &q) { return std::abs(q.t - p.t) < 60e-6; });
    if (s == sent.end() || p.seed != seed || !std::isfinite(p.db))
      wrong++;
    else
      twice += s->got++ > 0;
  }
  for (const Sent &s : sent)
    if (const int part = s.t < 0.2 ? -1 : s.t < 1.2 ? 0 : s.t < 2.4 ? 1 : 2; part >= 0 && s.t < secs - 0.02)
      n[part] += s.got > 0, of[part]++;
  const bool ok = !wrong && !twice && n[0] >= of[0] - 2 && n[1] >= (what == Followed::Away ? 0.45 : what == Followed::Broken ? 0.98 : 0.93) * of[1] && n[2] >= of[2] - 2;
  CHECK(ok);
  if (!ok)
    std::printf("followed, case %d: %d of %d, %d of %d, %d of %d; %d wrong, %d twice\n", static_cast<int>(what), n[0], of[0], n[1], of[1], n[2], of[2], wrong, twice);
}

// Three links at once, all of them 3 dB over the noise from 1 s on: they do not take the time to look for them from each other
static void test_elrs_three() {
  using namespace studio::elrs;
  const Mode &m = *mode_for(250);
  const double fs = 20e6, centre = 2441e6, secs = 2.5;
  std::vector<std::complex<float>> x(static_cast<size_t>(secs * fs)), noise(1 << 20);
  std::mt19937 rng(43);
  std::normal_distribution<float> g(0, static_cast<float>(std::sqrt(fs / (2 * kBw))));
  for (auto &v : noise)
    v = {g(rng), g(rng)};
  for (size_t i = 0; i < x.size(); i++)
    x[i] = noise[(i + i / noise.size() * 7919) % noise.size()];
  int sent[3] = {0}, got[3] = {0};
  for (int l = 0; l < 3; l++) {
    double mhz = 0;
    for (int k = 0; (k + 2) * 4e-3 < secs; k++) {
      if (k % m.hop_every == 0)
        mhz = 2400.4 + static_cast<int>(rng() % 80); // (3 in 4 of its packets are outside the span)
      const double t = 3e-3 + l * 0.37e-3 + k * 4e-3 * (1 + l * 5e-6), off = mhz * 1e6 - centre;
      if (std::abs(off) > fs / 2 - 0.6e6)
        continue;
      const int ch[4] = {static_cast<int>(rng() % 1024), 517, k % 1024, 513};
      uint8_t b[kBytes];
      elrs_packet(b, kSticks, ch, 0x85, static_cast<uint16_t>(0x1234 + 0x0A0B * l));
      std::vector<int> syms;
      symbols_from_bytes(b, m, syms);
      const auto y = elrs_burst(m, syms, fs, off + 20e3, 0, 1, 0);
      const size_t at = static_cast<size_t>(t * fs);
      for (size_t i = 0; i < y.size() && at + i < x.size(); i++)
        x[at + i] += (t < 1 ? 10.f : 1.41f) * y[i];
      sent[l] += t > 1.01 && t < secs - 0.02;
    }
  }
  Scanner sc;
  sc.reset(fs, centre);
  std::vector<studio::elrs::Packet> all;
  for (size_t i = 0; i + 8192 <= x.size(); i += 8192)
    sc.feed(&x[i], 8192, static_cast<double>(i + 8192) / fs, 0, all);
  for (const auto &p : all)
    for (int l = 0; l < 3; l++)
      got[l] += p.seed == 0x1234 + 0x0A0B * l && p.t > 1.01 && p.t < secs - 0.02;
  for (int l = 0; l < 3; l++)
    CHECK(sent[l] > 50 && got[l] >= 0.9 * sent[l]);
  if (g_fail)
    std::printf("three: %d of %d, %d of %d, %d of %d\n", got[0], sent[0], got[1], sent[1], got[2], sent[2]);
}

int main() {
  for (const Followed what : {Followed::Version4, Followed::Quiet, Followed::Tail, Followed::Zeros, Followed::Away, Followed::Restart, Followed::Mirrored, Followed::Cut, Followed::Broken})
    test_elrs_followed(what);
  test_elrs_three();
  test_elrs_unread();
  test_elrs_fades(50, -5, 0.9), test_elrs_fades(150, -2, 0.9), test_elrs_fades(250, 0, 0.85), test_elrs_fades(333, 4, 0.85), test_elrs_fades(500, 7, 0.5);
  test_elrs_fades(50, -8, 0.9, true), test_elrs_fades(250, -3, 0.85, true);
  test_elrs_among_others(333), test_elrs_among_others(500);
  test_elrs();
  test_elrs_starts();
  test_elrs_steps();
  test_elrs_copy();
  test_elrs_narrow(2.5e6, 2); // an 8812BU on a slow USB 2 host
  test_elrs_narrow(5e6, 4);
  test_elrs_narrow(10e6, 10);
  test_elrs_scanner(40e6, 2440e6, 40); // 2420.4 .. 2459.4
  test_elrs_scanner(80e6, 2442e6, 78); // 2402.4 .. 2479.4: an MT7922
  for (const int rate : {50, 150, 250, 500})
    for (const int ota : {3, 4})
      test_elrs_family(rate, ota, true);
  test_elrs_wide_folded();
  test_elrs_family(250, 3, false), test_elrs_family(250, 4, false), test_elrs_family(250, 3, false, true);
  return g_fail ? 1 : 0;
}
