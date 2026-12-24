// SPDX-License-Identifier: GPL-2.0-only
// enhance_fields: fields out of fpvNOW's analog decoder, for measuring what is done to the picture after it
// (against the pictures they were made of, or with a setting on and off).
//
//   enhance_fields OUT.fld --frames REF.rgb [--n FIELDS] [--cnr DB] [--seed N]
//     a synthetic PAL transmitter showing REF.rgb (720 x 576 RGB24, one whole picture a field, 50 a second): the
//     field's own lines of each, through FM and noise. The transmitter is fpvDROID's kp_gen's (native/tools/kp_gen.cpp,
//     from Play RX, GPL-2.0), with pictures in place of its test card, its colour held to 1.3 MHz and its brightness to 5.
//   enhance_fields OUT.fld --rec PREFIX [--shift HZ] [--n FIELDS] [--skip S] [--add-noise COUNTS]
//     wsdr-studio's two-antenna recording (PREFIX.u64), its antennas combined, as src/decode.cpp has it
//     [--only a|b]: one antenna by itself
//   [--doubled] each line twice in place of Smooth lines; [--no-noise-filter]; [--trap] the sound carrier taken out (src/sound_trap.h)
//
// OUT.fld: for every field an int32 width, height, upper (its lines are the even ones), n (--frames: which picture it
// is of, else a count), the rows' noise over carrier (height floats) and the picture (RGBX).
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

#include "../external/wsdr-studio/src/kp/line_quality.h"
#include "../src/field_side.h"
#include "../src/sound_trap.h"

namespace {

using cf = std::complex<float>;
constexpr double kFs = 40e6, kPi = 3.14159265358979323846;
constexpr int kW = 720, kH = 576, kLine = 2560; // (a PAL line: 64 us)

// A low-pass (windowed sinc) with its -6 dB at fc
std::vector<float> lowpass(double fc, int half) {
  std::vector<float> h(2 * half + 1);
  double sum = 0;
  for (int i = -half; i <= half; i++) {
    const double x = 2 * fc / kFs * i, w = 0.5 + 0.5 * std::cos(kPi * i / (half + 1));
    sum += h[i + half] = static_cast<float>((i ? std::sin(kPi * x) / (kPi * x) : 1) * w);
  }
  for (float &v : h) v /= static_cast<float>(sum);
  return h;
}

class Transmitter {
public:
  Transmitter(std::vector<uint8_t> rgb, double cnr_db, unsigned seed) : _rgb(std::move(rgb)), _noise(1 << 22), _g(seed) {
    std::normal_distribution<float> nd(0, static_cast<float>(kAmp * std::pow(10, -cnr_db / 20) / std::sqrt(2.0)));
    for (cf &v : _noise) v = {nd(_g), nd(_g)};
  }
  int pictures() const { return static_cast<int>(_rgb.size() / (kW * kH * 3)); }
  // Half-line h of field n (kp_gen's numbering), 1280 samples
  void half_line(int64_t n, int k, cf *out) {
    float ire[kLine / 2];
    const int field = static_cast<int>(n & 1);
    const int64_t h = (n / 2) * 1250 + field * 625 + k; // (since the start)
    const int kb = k + 5;
    const double us = 1e6 / kFs;
    if (kb < 15) {
      const double sync = kb >= 5 && kb < 10 ? 32 - 4.7 : 2.3;
      for (int i = 0; i < kLine / 2; i++) ire[i] = i * us < sync ? kSync : 0;
    } else {
      const bool start = ((field * 625 + k) & 1) == 0;
      if (start) line(n, k, h);
      // (the field's first half line, if it begins half way: blank)
      if (start || _have) std::memcpy(ire, _ire + (start ? 0 : kLine / 2), sizeof ire);
      else std::memset(ire, 0, sizeof ire);
      _have = start;
    }
    size_t at = _g() & (_noise.size() - 1);
    for (int i = 0; i < kLine / 2; i++) {
      _phase += 2 * kPi * 8e6 / kFs * ((ire[i] - kSync) / (100 - kSync) - 0.5);
      if (_phase > kPi) _phase -= 2 * kPi;
      if (_phase < -kPi) _phase += 2 * kPi;
      const float p = static_cast<float>(_phase);
      const cf v = cf(kAmp * cosf(p), kAmp * sinf(p)) + _noise[(at + i) & (_noise.size() - 1)];
      out[i] = {std::nearbyint(v.real()), std::nearbyint(v.imag())};
    }
  }

private:
  static constexpr float kSync = -300 / 7.f, kAmp = 600;
  void line(int64_t n, int k, int64_t h) {
    const bool v_as_is = (h / 2) & 1;
    const double w = 2 * kPi * 4433618.75 / kFs, t0 = static_cast<double>(h) * (kLine / 2);
    for (int i = 0; i < kLine; i++) _ire[i] = i < 188 ? kSync : 0;
    for (int i = 212; i < 302; i++) _ire[i] = static_cast<float>(150 / 7.0 * std::sin(std::fmod(w * (t0 + i), 2 * kPi) + (v_as_is ? 0.75 : 1.25) * kPi));
    // the frame's line by when it comes after the field's vertical sync, two to a line's time: the decoder's window
    // begins at its line 22, the upper field's half a line earlier
    const int row = k - 43;
    if (row < 0 || row >= kH) return;
    const uint8_t *px = _rgb.data() + (static_cast<size_t>(n % pictures()) * kH + row) * kW * 3;
    // the row's pixels stand where the decoder's do (PictureWindow: 0.075 us each)
    static const std::vector<float> ly = lowpass(5.0e6, 24), lc = lowpass(1.3e6, 60);
    constexpr int kPad = 64;
    std::vector<float> y(kLine + 2 * kPad), u(y.size()), v(y.size());
    const double per = kp::kPal.window.width_us * 40 / kW, x0 = kp::kPal.window.start_us * 40 + 1.7 * per; // (1.7: as measured, its sync by the pulse's edge)
    for (int i = 0; i < kLine; i++) {
      const double x = (i - x0) / per;
      const int a = static_cast<int>(std::floor(x));
      if (a < 0 || a >= kW) continue;
      const float f = static_cast<float>(x - a);
      float c[3];
      for (int j = 0; j < 3; j++) c[j] = (px[3 * a + j] * (1 - f) + px[3 * std::min(a + 1, kW - 1) + j] * f) / 255;
      const float l = 0.299f * c[0] + 0.587f * c[1] + 0.114f * c[2];
      y[i + kPad] = l, u[i + kPad] = 0.492f * (c[2] - l), v[i + kPad] = 0.877f * (c[0] - l);
    }
    const auto fir = [](const std::vector<float> &h, const float *x) {
      const int half = static_cast<int>(h.size() / 2);
      float s = 0;
      for (int j = 0; j < static_cast<int>(h.size()); j++) s += h[j] * x[j - half];
      return s;
    };
    for (int i = 380; i < kLine - 30; i++) {
      const double ph = std::fmod(w * (t0 + i), 2 * kPi);
      _ire[i] = 100 * (fir(ly, &y[i + kPad]) + fir(lc, &u[i + kPad]) * static_cast<float>(std::sin(ph)) +
                       (v_as_is ? 1 : -1) * fir(lc, &v[i + kPad]) * static_cast<float>(std::cos(ph)));
    }
  }
  std::vector<uint8_t> _rgb;
  std::vector<cf> _noise;
  std::mt19937 _g;
  float _ire[kLine];
  bool _have = false;
  double _phase = 0;
};

} // namespace

int main(int argc, char **argv) {
  if (argc < 4) return std::fprintf(stderr, "usage: see the top of tools/enhance_fields.cpp\n"), 2;
  std::string frames, rec, only;
  bool trap_on = false;
  int n = 40;
  double cnr = 30, shift = 0, skip = 0, add = 0;
  unsigned seed = 1;
  kp::PictureOpts opts{.comb = true, .smooth_lines = true, .hold_torn = true, .noise_filter = true, .follow_carrier = true}; // (fpvNOW's defaults)
  for (int i = 2; i < argc; i++) {
    const std::string a = argv[i];
    const auto next = [&] { return i + 1 < argc ? argv[++i] : (std::fprintf(stderr, "%s: a value\n", a.c_str()), std::exit(2), ""); };
    if (a == "--frames") frames = next();
    else if (a == "--rec") rec = next();
    else if (a == "--n") n = std::atoi(next());
    else if (a == "--cnr") cnr = std::atof(next());
    else if (a == "--seed") seed = static_cast<unsigned>(std::atoi(next()));
    else if (a == "--shift") shift = std::atof(next());
    else if (a == "--skip") skip = std::atof(next());
    else if (a == "--add-noise") add = std::atof(next());
    else if (a == "--only") only = next();
    else if (a == "--trap") trap_on = true;
    else if (a == "--doubled") opts.smooth_lines = false;
    else if (a == "--no-noise-filter") opts.noise_filter = false;
    else return std::fprintf(stderr, "%s?\n", a.c_str()), 2;
  }
  FILE *out = std::fopen(argv[1], "wb");
  if (!out) return std::perror(argv[1]), 1;
  const double fs = kFs;
  int put = 0, seen = 0, wrong = 0;
  double t = 1; // (the stream's clock; 0 is "not known")
  kp::LineQuality lq(fs, kp::LineQuality::kLag + 2 * kp::LineQuality::kLine);
  std::vector<uint8_t> px;
  std::vector<float> q;
  std::unique_ptr<kp::FrontEnd> fe;
  fe = std::make_unique<kp::FrontEnd>(fs, shift, [&](const kp::Frame &f) {
    const kp::DecoderStats st = fe->stats();
    if (!f.finished() || st.acquiring || f.times.t_first <= 0 || put >= n) return;
    const int upper = fpv::field_is_upper(st, f);
    // (the picture's time, in fields: its first row is line 23 of its field)
    const int of = frames.empty() ? seen : static_cast<int>(std::floor((f.times.t_first - 1) / 0.02));
    if (seen++ < 12) return; // (the levels and the colour settle)
    if (!frames.empty() && upper != (of & 1)) wrong++;
    q.assign(f.height, kp::LineQuality::kNone);
    lq.rows(f, q);
    px.resize(static_cast<size_t>(f.width) * f.height * 4);
    f.copy_rows(px.data(), 0, f.height);
    const int32_t head[4] = {f.width, f.height, upper, of};
    std::fwrite(head, sizeof head, 1, out), std::fwrite(q.data(), 4, q.size(), out), std::fwrite(px.data(), 1, px.size(), out);
    put++;
  }, kp::DecoderOpts{}, opts);
  std::vector<cf> a(8192), b(8192);
  kp::Demodulated d;
  const auto feed = [&] {
    t += static_cast<double>(a.size()) / fs;
    lq.feed(a.data(), a.size(), t);
    fe->demod(a.data(), a.size(), d);
    d.t_end = t;
    static fpv::SoundTrap trap;
    if (trap_on) trap.run(d.d.data(), d.d.size());
    fe->decode(d);
  };
  if (!frames.empty()) {
    FILE *f = std::fopen(frames.c_str(), "rb");
    if (!f) return std::perror(frames.c_str()), 1;
    std::vector<uint8_t> rgb;
    std::fseek(f, 0, SEEK_END), rgb.resize(static_cast<size_t>(std::ftell(f)) / (kW * kH * 3) * (kW * kH * 3)), std::rewind(f);
    if (rgb.empty() || std::fread(rgb.data(), 1, rgb.size(), f) != rgb.size()) return std::fprintf(stderr, "%s: no pictures\n", frames.c_str()), 1;
    std::fclose(f);
    Transmitter tx(std::move(rgb), cnr, seed);
    a.resize(kLine / 2);
    for (int64_t fld = 0; put < n && fld < n + 100; fld++)
      for (int k = 0; k < 625; k++) tx.half_line(fld, k, a.data()), feed();
  } else {
    FILE *f = std::fopen((rec + ".u64").c_str(), "rb");
    if (!f) return std::perror(rec.c_str()), 1;
    std::fseek(f, static_cast<long>(skip * fs / 8192) * 8192 * 8, SEEK_SET);
    kp::Combiner comb(kp::Combiner::Stream{fs, shift});
    std::vector<uint64_t> w(8192);
    std::mt19937 g(seed);
    std::normal_distribution<float> nd(0, static_cast<float>(add / std::sqrt(2.0)));
    std::vector<cf> noise(add > 0 ? 1 << 22 : 0);
    for (cf &v : noise) v = {nd(g), nd(g)};
    const auto s12 = [](uint64_t v, int at) { return static_cast<float>((static_cast<int>((v >> at) & 0xfff) ^ 0x800) - 0x800); };
    while (put < n && std::fread(w.data(), 8, w.size(), f) == w.size()) {
      for (size_t i = 0; i < w.size(); i++) a[i] = {s12(w[i], 0), s12(w[i], 12)}, b[i] = {s12(w[i], 24), s12(w[i], 36)};
      if (add > 0) {
        const size_t pa = g(), pb = g();
        for (size_t i = 0; i < w.size(); i++) a[i] += noise[(pa + i) & (noise.size() - 1)], b[i] += noise[(pb + i) & (noise.size() - 1)];
      }
      if (only == "b") a = b;
      if (only.empty()) comb.process(a.data(), b.data(), a.size());
      feed();
    }
    std::fclose(f);
  }
  std::fclose(out);
  const kp::DecoderStats st = fe->stats();
  std::fprintf(stderr, "%s: %d fields, %s, colour %d, lines locked %.1f %%, losses %llu, sync S/N %.1f%s\n", argv[1], put, st.std_name, st.colour,
               100. * static_cast<double>(st.lines_locked) / static_cast<double>(std::max<uint64_t>(st.lines, 1)),
               static_cast<unsigned long long>(st.losses), st.sync_snr, frames.empty() ? "" : (", wrong side: " + std::to_string(wrong)).c_str());
  return put ? 0 : 1;
}
