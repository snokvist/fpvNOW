// SPDX-License-Identifier: GPL-2.0-only
// An AIC8800D80's packets (src/aic_card.cpp) through the real decoder, in real time and without the chip: a transmitter that is not there
// (sim/transmitter.h), its samples in the chip's 4+4 bits, one antenna, tuned right on the channel.
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <thread>
#include <vector>

#include "../sim/transmitter.h"
#include "../src/aic_samples.h"
#include "../src/decode.h"
#include "../src/pci_feed.h"
#include "../src/recorder.h"
#include "../src/sound.h"
#include "../src/unpack.h"
#include "aic8800_unpack.h"

static int failed = 0;
#define CHECK(x) ((x) ? void() : void((failed++, std::printf("%s:%d: %s\n", __FILE__, __LINE__, #x))))

static bool within(double s, const std::function<bool()> &f) {
  for (const double end = fpv::steady_s() + s; !f(); std::this_thread::sleep_for(std::chrono::milliseconds(5)))
    if (fpv::steady_s() > end)
      return false;
  return true;
}

// waybeam-sdr's aic8800_unpack() backwards
static void pack(const std::vector<std::complex<float>> &x, float size, std::vector<uint8_t> &to) {
  const auto nibble = [&](float v) { return static_cast<uint8_t>(std::clamp(std::lround((v * size + 30) / 4), 0L, 15L)); };
  to.assign(x.size(), 0);
  for (size_t k = 0; k + 4 <= x.size(); k += 4) {
    const auto i = [&](size_t s) { return nibble(x[k + s].real()); };
    const auto q = [&](size_t s) { return nibble(x[k + s].imag()); };
    to[k] = static_cast<uint8_t>(q(1) << 4 | q(3)), to[k + 1] = static_cast<uint8_t>(q(0) << 4 | q(2));
    to[k + 2] = static_cast<uint8_t>(i(1) << 4 | i(3)), to[k + 3] = static_cast<uint8_t>(i(0) << 4 | i(2));
  }
}

int main() {
  constexpr size_t kBank = 7744;
  { // the samples, against waybeam-sdr's
    std::vector<uint8_t> raw(kBank);
    for (size_t k = 0; k < raw.size(); k++)
      raw[k] = static_cast<uint8_t>(k * 167 + k / 251);
    std::vector<int8_t> iq(2 * kBank);
    wsdr::aic8800_unpack(raw.data(), iq.data(), kBank);
    for (const size_t each : {1, 4, 8}) {
      std::vector<std::complex<float>> got;
      fpv::aic_floats(raw.data(), kBank, each, got);
      bool same = got.size() == kBank / each;
      for (size_t k = 0; same && k < got.size(); k++)
        same = got[k] == std::complex<float>(iq[2 * each * k] / 4.f, iq[2 * each * k + 1] / 4.f);
      CHECK(same);
    }
#ifdef __aarch64__
    std::vector<uint16_t> r(kBank), q(kBank);
    kp::aic8800_halves(raw.data(), kBank, r.data(), q.data());
    bool same = true;
    for (size_t k = 0; k < kBank; k++) {
      __fp16 a, b;
      std::memcpy(&a, &r[k], 2), std::memcpy(&b, &q[k], 2);
      same &= a == iq[2 * k] / 4.f && b == iq[2 * k + 1] / 4.f;
    }
    CHECK(same);
#endif
  }

  fpv::Sound sound;
  fpv::Recorder rec;
  fpv::Picture pic(1, true, rec, sound);
  auto feed = std::make_unique<fpv::PciFeed>();
  feed->want_hz = 5805e6, feed->want_igi = 0, feed->put = 0;
  auto sink = std::make_shared<fpv::BankSink>();
  auto rx = std::make_unique<fpv::Adapter>(0, *feed, sink, 20, kp::PictureOpts{.comb = true, .smooth_lines = true}, pic, true);
  CHECK(rx->describe() == "AIC8800D80" && rx->gain_max() == 54 && rx->gain_now() == -1);

  std::atomic<bool> stop{false}, hole{false};
  std::atomic<uint64_t> late{0};
  constexpr double kOn = 5843e6; // R6
  std::thread chip([&] {
    std::vector<uint8_t> grey(720 * 576 * 4, 128), words(kBank * 8), raw;
    sim::Transmitter tx(sim::Transmitter::Standard::Pal, [&] { return sim::Image{grey.data(), 720, 576}; });
    std::vector<std::complex<float>> a(kBank), b(kBank);
    wsdr::BankMeta m;
    m.fs = 20e6, m.paths = 1;
    double due = fpv::steady_s();
    while (!stop) {
      if (const double hz = feed->want_hz; hz != m.centre_hz)
        m.centre_hz = hz, m.gen++, m.seq = 0;
      tx.make(kBank, kOn - m.centre_hz, {30, 30}, words.data());
      fpv::unpack(words.data(), kBank, a.data(), b.data());
      pack(a, 0.04f, raw);
      due += kBank / m.fs;
      if (const double t = fpv::steady_s(); t < due)
        std::this_thread::sleep_for(std::chrono::duration<double>(due - t));
      else if (t > due + 0.05) // (a busy machine)
        due = t, late++;
      if (!hole.exchange(false)) {
        m.t_utc = fpv::now_s() - kBank / m.fs;
        const std::lock_guard l(sink->m);
        if (sink->to)
          sink->to->bank(raw.data(), raw.size(), m, [] { return true; });
      }
      m.seq++, feed->put++;
    }
  });

  const auto locked = [&] { return !rx->stats().acquiring && rx->stats().lock_recent > 0.9f; };
  rx->tune(kOn);
  CHECK(feed->want_hz == kOn); // (right on it)
  CHECK(within(20, locked) && std::string(rx->stats().std_name) == "PAL");
  fpv::Field f;
  const auto grey = [&] { return pic.take(f) && f.width == 720 && f.height == 576 && std::abs(f.px[(300 * 720 + 360) * 4 + 1] - 128) < 14; };
  CHECK(within(20, grey) && std::abs(fpv::now_s() - f.t_last) < 1);
  CHECK(within(5, [&] { return rx->picture_db() > 10; }));
  {
    int fields = 0, turns = 0; // the picture's two halves by turns
    uint64_t last = 0;
    bool side = false;
    for (const double end = fpv::steady_s() + 2; fpv::steady_s() < end; std::this_thread::sleep_for(std::chrono::microseconds(500)))
      if (pic.take(f) && f.done >= f.height / 2 && f.field != last) {
        if (f.field == last + 1)
          fields++, turns += side != f.upper;
        side = f.upper, last = f.field;
      }
    CHECK(fields > 60 && turns > fields * 0.95);
    std::printf("%d fields in 2 s, the other half %d times; %.1f dB; %s\n", fields, turns, static_cast<double>(rx->picture_db()), rx->status().c_str());
  }
  for (int k = 0; k < 20; k++)
    hole = true, std::this_thread::sleep_for(std::chrono::milliseconds(50));
  CHECK(within(5, locked) && within(5, grey));

  rx->set_gain(30); // Manual, and Auto again
  CHECK(feed->want_igi == 30 && rx->gain_now() == 30);
  rx->steer_gain();
  CHECK(feed->want_igi == -1 && rx->gain_now() == -1);

  rx->tune(5700e6);
  CHECK(within(20, [&] { return !locked(); }));
  rx->scan();
  CHECK(within(60, [&] { return rx->scan_state().done; }));
  const auto found = rx->scan_state().found;
  CHECK(found.size() == 1 && std::abs(found[0].mhz - kOn / 1e6) < 2);
  rx->tune(kOn);
  CHECK(within(20, locked));
  rx.reset(); // (while it streams)
  stop = true;
  chip.join();
  if (failed)
    std::printf("FAILED; the machine was too slow %llu times\n", static_cast<unsigned long long>(late.load()));
  return failed != 0;
}
