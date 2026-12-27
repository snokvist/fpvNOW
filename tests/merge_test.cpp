// SPDX-License-Identifier: GPL-2.0-only
// The merge of several adapters' pictures and the line quality it goes by (third_party/wsdr-studio/kp): wsdr-studio's own
// tests of them (tests/test_core.cpp there), unchanged; and test_field_merge_clock_back and test_field_merge_one for the changes here.
#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <utility>
#include <vector>

#include "../third_party/wsdr-studio/kp/field_merge.h"
#include "../third_party/wsdr-studio/kp/line_quality.h"

static int g_fail = 0;
#define CHECK(c)                                                                                   \
  do {                                                                                             \
    if (!(c)) {                                                                                    \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);                                     \
      g_fail++;                                                                                    \
    }                                                                                              \
  } while (0)


// The field merge (src/kp/field_merge.h) on made-up fields: two adapters' rows averaged by 1 / (N/S)^2; the merged
// fields go out in time order, each once both have given theirs, also when one adapter's decoder runs more than a
// field behind; a field that comes after its moment went out is left out; one that stops giving fields is not waited
// for (at once when it says it has no field, or has gone; else after 0.1 s); a field of another size, or without
// capture times, is left out.
static void test_field_merge() {
  const int w = 4, h = 2;
  std::vector<uint8_t> a(w * h * 4, 100), b(w * h * 4, 200), small(2 * h * 4, 50);
  const auto frame = [&](const std::vector<uint8_t> &px, int width, double t) { return kp::Frame{px.data(), width, h, 0, h, kp::LineTimes{t, t + 0.015}}; };
  std::vector<std::pair<double, std::vector<uint8_t>>> got;
  kp::FieldMerge m(2, [&](const kp::Frame &f) { got.emplace_back(f.times.t_first, std::vector<uint8_t>(f.data, f.data + static_cast<size_t>(f.width) * f.height * 4)); });
  const float even[2] = {1, 1}, cleaner[2] = {1, 0.5f}, worse[2] = {1, 2};
  const auto row = [&](int r) { return got.back().second[r * w * 4]; };
  // The start: adapter 0's first field goes out alone (no other adapter known yet); adapter 1's of that moment is late
  m.field(0, frame(a, w, 0.98), even);
  CHECK(got.size() == 1);
  m.field(1, frame(b, w, 0.9801), even);
  CHECK(got.size() == 1);
  m.field(0, frame(a, w, 1.0), even);
  CHECK(got.size() == 1); // (waits for adapter 1's)
  m.field(1, frame(b, w, 1.0001), cleaner);
  CHECK(got.size() == 2 && row(0) == 150 && row(1) == 180); // (row 1: 1/0.25 against 1: 4:1 for adapter 1)
  m.field(0, frame(a, w, 1.02), cleaner);
  m.field(1, frame(b, w, 1.0201), worse); // row 1: 1/0.25 against 1/4: 16:1 for adapter 0
  CHECK(got.size() == 3 && row(0) == 150 && row(1) == 106); // (100 * 16/17 + 200 / 17 = 105.9)
  // Adapter 1 a field and more behind: still merged, in order
  for (double t : {1.04, 1.06, 1.08})
    m.field(0, frame(a, w, t), even);
  CHECK(got.size() == 3);
  for (double t : {1.0401, 1.0601})
    m.field(1, frame(b, w, t), even);
  CHECK(got.size() == 5 && got[3].first == 1.04 && got[4].first == 1.06 && row(0) == 150);
  m.field(1, frame(b, w, 1.0801), even);
  CHECK(got.size() == 6 && row(0) == 150);
  // Adapter 1's decoder loses the signal and says so: adapter 0's field goes out alone at once
  m.field(0, frame(a, w, 1.10), even);
  CHECK(got.size() == 6);
  m.none(1, 1.1001);
  CHECK(got.size() == 7 && row(0) == 100);
  // It goes: not waited for
  m.leave(1);
  m.field(0, frame(a, w, 1.12), even);
  CHECK(got.size() == 8 && row(0) == 100);
  // ... and back: waited for again; one that stops without a word, once its last field is 0.1 s old
  m.field(1, frame(b, w, 1.1401), even);
  for (int k = 0; k < 7; k++)
    m.field(0, frame(a, w, 1.14 + 0.02 * k), even);
  CHECK(got.size() == 15 && got[8].second[0] == 150 && row(0) == 100); // (1.14 merged; 1.16 to 1.26 once it is 0.1 s quiet)
  const size_t n = got.size();
  m.field(0, frame(a, w, 1.30), even);
  m.field(1, frame(small, 2, 1.3001), even); // (back, another size: left out of 1.30's, which adapter 0's set)
  m.field(0, frame(a, w, 1.32), even);
  CHECK(got.size() == n + 1 && row(0) == 100);
  for (size_t i = 1; i < got.size(); i++)
    CHECK(got[i].first > got[i - 1].first);
  m.field(0, frame(a, w, 0), even); // no capture times: not merged
  CHECK(got.size() == n + 1);
  CHECK(m.shares().size() == 2);
  // Each merged row's noise (rows()): two alike, half each one's; a decoder weighed down (weight: a grey one) keeps its
  // own q where the other's row is not known, and a row known by neither is not known
  kp::FieldMerge r(2, [](const kp::Frame &) {});
  r.field(0, frame(a, w, 1.98), even); // (the first goes out alone: then both are known)
  r.field(1, frame(b, w, 1.9801), even);
  const float none[2] = {kp::LineQuality::kNone, kp::LineQuality::kNone}, one[2] = {0.04f, kp::LineQuality::kNone};
  r.field(0, frame(a, w, 2.0), cleaner);
  r.field(1, frame(b, w, 2.0001), cleaner);
  CHECK(std::abs(r.rows()[0] - 0.5f) < 1e-4f && std::abs(r.rows()[1] - 0.25f) < 1e-4f);
  r.field(0, frame(a, w, 2.02), one, 0.01f);
  r.field(1, frame(b, w, 2.0201), none);
  CHECK(std::abs(r.rows()[0] - 0.04f) < 1e-3f && r.rows()[1] == kp::LineQuality::kNone);
}

// The field merge in strips (FieldMerge::strip): two adapters' strips, cut at their own lines and come in turn, give
// the same picture and rows' noise as their whole fields merged; merged rows go out as soon as both have given them,
// in order down the picture; an adapter more than kStripLag behind is not waited for (its rows of that moment left
// out), and is again once it has caught up; one that has no field (none()), even with later times than the others'
// rows, or whose picture is of another size, is not waited for; a lagging adapter's field older than a moment part
// gone out is left out.
static void test_field_merge_strips() {
  const int w = 2, h = 8;
  const double line = 1e-3, period = h * line; // (made up: a row every ms, the fields one after the other)
  const auto pixels = [&](int s, int k) { // (adapter s's field of moment k: its rows differ by row and adapter)
    std::vector<uint8_t> px(w * h * 4);
    for (int r = 0; r < h; r++)
      std::fill_n(px.begin() + r * w * 4, w * 4, static_cast<uint8_t>(40 + 20 * s + 7 * r + 3 * k));
    return px;
  };
  const auto noise = [&](int s, int k) {
    std::vector<float> q(h);
    for (int r = 0; r < h; r++)
      q[r] = 0.05f + 0.03f * static_cast<float>((r + s * 3 + k) % 5);
    return q;
  };
  const auto strip = [&](const std::vector<uint8_t> &px, double t, int y0, int y1, int height = 8) { // (8: h)
    return kp::Frame{px.data(), w, height, y0, y1, kp::LineTimes{t + line * y0, t + line * (y1 - 1)}};
  };
  std::vector<uint8_t> pic(w * h * 4, 0); // (the picture as the sink's frames leave it)
  std::vector<std::pair<int, int>> parts;
  kp::FieldMerge m(2, [&](const kp::Frame &f) {
    f.copy_rows(pic.data(), f.y0, f.y1);
    parts.emplace_back(f.y0, f.y1);
  });
  const auto feed = [&](int k, double t) { // (adapter 0 cuts at 3 and 6, adapter 1 at 5; in turn)
    const auto a = pixels(0, k), b = pixels(1, k);
    m.strip(0, strip(a, t, 0, 3), noise(0, k));
    m.strip(1, strip(b, t + 1e-5, 0, 5), noise(1, k));
    m.strip(0, strip(a, t, 3, 6), noise(0, k));
    m.strip(1, strip(b, t + 1e-5, 5, 8), noise(1, k));
    m.strip(0, strip(a, t, 6, 8), noise(0, k));
  };
  m.none(1, 1.0 + 0.05); // (adapter 1 searching before any strip: its time now is not a row; adapter 0 not lagging)
  feed(0, 1.0); // (the start: adapter 1 not known yet when adapter 0's first rows go out)
  CHECK(parts.front() == std::make_pair(0, 3));
  for (int k = 1; k < 4; k++) {
    const double t = 1.0 + period * k;
    parts.clear();
    feed(k, t);
    CHECK((parts == std::vector<std::pair<int, int>>{{0, 3}, {3, 5}, {5, 6}, {6, 8}}));
    // ... the same as the whole fields merged
    std::vector<uint8_t> want;
    kp::FieldMerge ref(2, [&](const kp::Frame &f) { want.assign(f.data, f.data + w * h * 4); });
    const auto a = pixels(0, k), b = pixels(1, k);
    for (double u : {t - period, t}) { // (the first: both adapters known from then on)
      ref.field(0, kp::Frame{a.data(), w, h, 0, h, kp::LineTimes{u, u + line * (h - 1)}}, noise(0, k));
      ref.field(1, kp::Frame{b.data(), w, h, 0, h, kp::LineTimes{u + 1e-5, u + 1e-5 + line * (h - 1)}}, noise(1, k));
    }
    CHECK(pic == want);
    for (int r = 0; r < h; r++)
      CHECK(std::abs(m.rows()[r] - ref.rows()[r]) < 1e-6f);
  }
  CHECK(std::abs(m.shares()[0] + m.shares()[1] - 1) < 1e-4f && m.shares()[0] > 0.1f && m.shares()[1] > 0.1f);
  // Adapter 1 stalls after its first strip of moment 4: waited for until adapter 0 is kStripLag past its newest row
  double t = 1.0 + period * 4;
  auto a = pixels(0, 4), b = pixels(1, 4);
  m.strip(1, strip(b, t + 1e-5, 0, 1), noise(1, 4));
  m.strip(0, strip(a, t, 0, 1), noise(0, 4));
  m.strip(0, strip(a, t, 1, 3), noise(0, 4)); // (row 2 at t + 2 ms: adapter 1 2 ms behind)
  CHECK(parts.back() == std::make_pair(0, 1));
  m.strip(0, strip(a, t, 3, 8), noise(0, 4)); // (row 7 at t + 7 ms: 7 ms behind, not waited for)
  CHECK(parts.back() == std::make_pair(1, 8) && pic[7 * w * 4] == a[7 * w * 4]);
  m.strip(1, strip(b, t + 1e-5, 1, 8), noise(1, 4)); // (its rows of a moment gone out: left out)
  CHECK(parts.back() == std::make_pair(1, 8));
  // ... caught up: waited for again
  t += period, a = pixels(0, 5), b = pixels(1, 5);
  m.strip(1, strip(b, t + 1e-5, 0, 4), noise(1, 5));
  CHECK(parts.back() == std::make_pair(1, 8));
  m.strip(0, strip(a, t, 0, 4), noise(0, 5));
  CHECK(parts.back() == std::make_pair(0, 4) && pic[0] != a[0] && pic[0] != b[0]);
  // Adapter 1 has no field after all (its decoder lost the signal, or it went to ExpressLRS): not waited for, and
  // its none()'s later times do not make adapter 0 lag (a decoder a few ms late is still waited for)
  m.none(1, t + 0.05);
  m.strip(0, strip(a, t, 4, 8), noise(0, 5));
  CHECK(parts.back() == std::make_pair(4, 8) && pic[5 * w * 4] == a[5 * w * 4]);
  t += period, a = pixels(0, 6);
  m.strip(0, strip(a, t, 0, 3), noise(0, 6));
  m.none(1, t + 0.1);
  CHECK(parts.back() == std::make_pair(0, 3));
  m.strip(0, strip(a, t, 3, 8), noise(0, 6));
  CHECK(parts.back() == std::make_pair(3, 8));
  // A picture of another size (another standard): not waited for
  t += period, a = pixels(0, 7);
  m.strip(0, strip(a, t, 0, 3), noise(0, 7));
  m.strip(1, strip(pixels(1, 7), t + 1e-5, 0, 2, h - 2), noise(1, 7));
  m.strip(0, strip(a, t, 3, 8), noise(0, 7));
  CHECK(parts.back() == std::make_pair(3, 8));
  // A field of adapter 1's (far behind) of a moment adapter 0 skipped, older than the one with rows out: left out,
  // not put before it
  t += 2 * period, a = pixels(0, 8);
  m.strip(0, strip(a, t, 0, 2), noise(0, 8));
  CHECK(parts.back() == std::make_pair(0, 2));
  m.strip(1, strip(pixels(1, 7), t - period, 0, 8), noise(1, 7));
  CHECK(parts.back() == std::make_pair(0, 2));
  m.strip(0, strip(a, t, 2, 8), noise(0, 8));
  CHECK(parts.back() == std::make_pair(2, 8));
  for (size_t i = 1; i < parts.size(); i++)
    CHECK(parts[i].first == parts[i - 1].second % h);
}

// The line quality (src/kp/line_quality.h): a constant-envelope carrier with noise at N/S 0.1 reads 0.1, and a
// burst of noise 2 ms long reads high on the rows drawn from it alone (rows placed by the field's LineTimes); after
// a hole, the lines before it are still known and those over it are not.
static void test_line_quality() {
  const double fs = 40e6;
  kp::LineQuality q(fs);
  std::mt19937 rng(3);
  std::normal_distribution<float> g(0, std::sqrt(0.1f / 2));
  std::vector<std::complex<float>> x(8192);
  const double t0 = 100;
  double t = t0, ph = 0;
  const double burst = t0 + 0.01; // (2 ms of it, noise 10 times stronger)
  for (int k = 0; k < 100; k++) {
    for (size_t i = 0; i < x.size(); i++) {
      const double ti = t + static_cast<double>(i) / fs;
      const float n = ti >= burst && ti < burst + 2e-3 ? 3.2f : 1.f;
      x[i] = std::polar(1.f, static_cast<float>(ph)) + n * std::complex<float>(g(rng), g(rng)) + std::complex<float>(0.3f, -0.2f); // (and a DC)
      ph += 0.7;
    }
    t += 8192 / fs;
    q.feed(x.data(), x.size(), t);
  }
  const float r = q.at(t - 0.005, t);
  CHECK(r > 0.08f && r < 0.12f && q.at(burst + 0.5e-3, burst + 1.5e-3) > 0.5f);
  { // at 20 MS/s a clean carrier reads kCut (its envelope ripples there), a noisy one what it is
    std::mt19937 rc(5);
    std::vector<std::complex<float>> xc(8192);
    for (const double f : {20e6})
      for (const float nl : {0.01f, 0.1f}) {
        kp::LineQuality c(f);
        std::normal_distribution<float> gn(0, std::sqrt(nl / 2));
        double tc = t0, pc = 0;
        for (int k = 0; k < 20; k++) {
          for (auto &v : xc)
            v = std::polar(1.f, static_cast<float>(pc += 0.7)) + std::complex<float>(gn(rc), gn(rc));
          c.feed(xc.data(), xc.size(), tc += 8192 / f);
        }
        const float v = c.at(tc - 0.002, tc), want = std::max(nl, kp::LineQuality::kCut);
        CHECK(v > 0.8f * want && v < 1.2f * want);
      }
  }
  CHECK(q.at(t + 1, t + 2) == kp::LineQuality::kNone);
  // A field drawn from t0 + 2 ms to t0 + 20 ms, 576 rows: the burst's rows are those drawn 8 ms in, plus the delay
  std::vector<uint8_t> px(720 * 576 * 4);
  std::vector<float> rows(576, -1);
  const double f0 = t0 + 0.002, f1 = t0 + 0.020, per = (f1 - f0) / 575;
  q.rows(kp::Frame{px.data(), 720, 576, 0, 576, kp::LineTimes{f0, f1}}, rows);
  int high = 0, wrong = 0;
  for (int k = 0; k < 576; k++) {
    const double tk = f0 + k * per - kp::LineQuality::kLag; // (its line's samples end here)
    const bool in = tk > burst + kp::LineQuality::kLine && tk < burst + 2e-3, out = tk < burst - 1e-4 || tk > burst + 2e-3 + kp::LineQuality::kLine + 1e-4;
    high += in && rows[k] > 0.5f;
    wrong += (in && rows[k] <= 0.5f) || (out && (rows[k] < 0.08f || rows[k] > 0.12f));
  }
  CHECK(high > 50 && wrong == 0);
  // A bank stamped 20 us early (the stamps jitter): the history stays
  const float r1 = q.at(t - 0.006, t - 0.005);
  t += 8192 / fs - 20e-6;
  q.feed(x.data(), x.size(), t);
  CHECK(r1 > 0.08f && r1 < 0.12f && q.at(t - 0.006 - 8192 / fs + 20e-6, t - 0.005 - 8192 / fs + 20e-6) == r1);
  // A hole of 4 banks
  q.lost();
  for (auto &v : x)
    v = std::polar(1.f, static_cast<float>(ph += 0.7)) + std::complex<float>(g(rng), g(rng));
  const double before = t;
  t += 5 * 8192 / fs;
  q.feed(x.data(), x.size(), t);
  CHECK(std::fabs(q.at(before - 0.005, before) - r) < 1e-4f); // (before it: still known)
  CHECK(q.at(before + 1e-4, before + 1e-4 + kp::LineQuality::kLine) == kp::LineQuality::kNone); // (over it: not)
  if (std::getenv("TEST_VERBOSE") || wrong)
    std::printf("  (line quality: N/S %.3f for 0.1, %d rows high over the burst, %d wrong)\n", r, high, wrong);
}

// The clock the capture times are on set back (NTP, by hand): the picture goes on at once, with one adapter and with two whose
// times step one after the other, also in the middle of a field; an adapter that is only late changes nothing. (fpvNOW's own)
static void test_field_merge_clock_back() {
  const int w = 4, h = 4;
  const std::vector<uint8_t> px(w * h * 4, 100);
  for (const bool strips : {false, true})
    for (const int n : {1, 2})
      for (const double back : {0.15, 0.6, 3.0, 3600.0})
        for (const int half : {0, 1}) { // (1: the step comes within a field)
          double sent = 0;
          int out = 0;
          kp::FieldMerge m(n, [&](const kp::Frame &f) { sent = f.y0 == 0 ? f.times.t_first : sent, out += f.y1 == h; });
          const float q[4] = {1, 1, 1, 1};
          const auto give = [&](int s, double t, double t_half) {
            if (!strips)
              return m.field(s, kp::Frame{px.data(), w, h, 0, h, kp::LineTimes{t, t_half + 0.015}}, q);
            m.strip(s, kp::Frame{px.data(), w, h, 0, 2, kp::LineTimes{t, t + 0.007}}, q);
            m.strip(s, kp::Frame{px.data(), w, h, 2, h, kp::LineTimes{t, t_half + 0.015}}, q);
          };
          double t = 5000;
          for (int k = 0; k < 20; k++, t += 0.02)
            for (int s = 0; s < n; s++)
              give(s, t + 1e-5 * s, t + 1e-5 * s);
          const int before = out;
          CHECK(before >= 19);
          for (int s = 0; s < n; s++) // (the first adapter's clock steps a field before the second's)
            give(s, s == 0 && !half ? t - back : t, s == 0 ? t - back : t);
          t += 0.02 - back;
          for (int k = 0; k < 10; k++, t += 0.02)
            for (int s = 0; s < n; s++)
              give(s, t + 1e-5 * s, t + 1e-5 * s);
          CHECK(out >= before + 9 && std::abs(sent - (t - 0.02)) < 1e-3);
        }
  // The step within a field's first strip (its first line by the old clock, its last by the new): that field alone is lost
  for (const int n : {1, 2}) {
    double sent = 0;
    int out = 0;
    kp::FieldMerge m(n, [&](const kp::Frame &f) { sent = f.y0 == 0 ? f.times.t_first : sent, out += f.y1 == h; });
    const float q[4] = {1, 1, 1, 1};
    double t = 5000;
    const auto give = [&](double back) {
      for (int s = 0; s < n; s++) {
        m.strip(s, kp::Frame{px.data(), w, h, 0, 2, kp::LineTimes{t, t + 0.007 - back}}, q);
        m.strip(s, kp::Frame{px.data(), w, h, 2, h, kp::LineTimes{t - back, t + 0.015 - back}}, q);
      }
      t += 0.02 - back;
    };
    for (int k = 0; k < 20; k++)
      give(0);
    const int before = out;
    give(3);
    for (int k = 0; k < 10; k++)
      give(0);
    CHECK(out >= before + 9 && std::abs(sent - (t - 0.02)) < 1e-3);
  }
  // Two adapters: the second gives one more field by the old clock, and then none (searching, or gone): the first's go on in 0.3 s
  for (const bool strips : {false, true})
    for (const bool gone : {false, true}) {
      double sent = 0;
      kp::FieldMerge m(2, [&](const kp::Frame &f) { sent = f.y0 == 0 ? f.times.t_first : sent; });
      const float q[4] = {1, 1, 1, 1};
      const auto give = [&](int s, double t) {
        const kp::Frame f{px.data(), w, h, 0, h, kp::LineTimes{t, t + 0.015}};
        strips ? m.strip(s, f, q) : m.field(s, f, q);
      };
      double t = 5000;
      for (int k = 0; k < 20; k++, t += 0.02)
        give(0, t), give(1, t + 1e-5);
      give(0, t - 3), give(1, t + 1e-5);
      gone ? m.leave(1) : m.none(1, t - 3 + 0.02);
      t += 0.02 - 3;
      for (int k = 0; k < 18; k++, t += 0.02) {
        give(0, t);
        if (!gone)
          m.none(1, t);
      }
      CHECK(std::abs(sent - (t - 0.02)) < 1e-3);
    }
  // ... its last field by the old clock cut off, or the rest of one in hand, and it is gone (leave): the same
  for (const bool begun : {false, true}) {
    double sent = 0;
    kp::FieldMerge m(2, [&](const kp::Frame &f) { sent = f.y0 == 0 ? f.times.t_first : sent; });
    const float q[4] = {1, 1, 1, 1};
    const auto half = [&](int s, double t, int y) { m.strip(s, kp::Frame{px.data(), w, h, y, y + 2, kp::LineTimes{t + 0.003 * y, t + 0.003 * y + 0.005}}, q); };
    double t = 5000;
    for (int k = 0; k < 20; k++, t += 0.02)
      for (const int y : {0, 2})
        half(0, t, y), half(1, t + 1e-5, y);
    half(0, t, 0), half(1, t + 1e-5, 0), half(0, t - 3, 2), half(1, t + 1e-5, 2);
    if (begun)
      half(1, t + 0.02, 0);
    t += 0.02 - 3;
    for (int k = 0; k < 25; k++, t += 0.02) {
      half(0, t, 0), half(0, t, 2);
      if (k == 5)
        m.leave(1);
    }
    CHECK(std::abs(sent - (t - 0.02)) < 1e-3);
  }
  // Late by less than that: left out as ever, and nothing goes out twice or out of order
  std::vector<double> got;
  kp::FieldMerge m(2, [&](const kp::Frame &f) { got.push_back(f.times.t_first); });
  const float q[4] = {1, 1, 1, 1};
  for (int k = 0; k < 100; k++) {
    m.field(0, kp::Frame{px.data(), w, h, 0, h, kp::LineTimes{10 + 0.02 * k, 10.015 + 0.02 * k}}, q);
    if (k >= 20 && k % 3 == 0) // (0.4 s behind the other one: past kAlive)
      m.field(1, kp::Frame{px.data(), w, h, 0, h, kp::LineTimes{9.6 + 0.02 * k, 9.615 + 0.02 * k}}, q);
  }
  CHECK(got.size() == 100);
  for (size_t i = 1; i < got.size(); i++)
    CHECK(got[i] > got[i - 1]);
}

// One adapter's strips go straight into the merged picture (`placed`). The same, to the bit, as by the way through a part of
// its own, which a merge for two takes that hears of one only: fields cut anywhere, broken off, with strips missing, of
// another size, and none(), leave() and a clock set back between them.
static void test_field_merge_one() {
  std::mt19937 g(5);
  const auto upto = [&](int n) { return static_cast<int>(g() % static_cast<unsigned>(n)); };
  int sizes = 0, strips = 0;
  for (int seed = 0; seed < 40; seed++) {
    struct Out {
      std::vector<uint8_t> px;
      std::vector<float> q;
      int w, h, y0, y1;
      double a, b;
      bool operator==(const Out &) const = default;
    };
    std::vector<Out> got[2];
    kp::FieldMerge *m[2];
    const auto sink = [&](int i) {
      return [&, i](const kp::Frame &f) {
        got[i].push_back({{f.data, f.data + static_cast<size_t>(f.width) * f.height * 4}, {m[i]->rows().begin(), m[i]->rows().end()}, f.width, f.height, f.y0, f.y1, f.times.t_first, f.times.t_last});
      };
    };
    kp::FieldMerge one(1, sink(0)), two(2, sink(1));
    m[0] = &one, m[1] = &two;
    double t = 100;
    int h = 12;
    for (int k = 0; k < 300; k++, t += 0.02) {
      if (upto(12) == 0)
        h = 8 + 2 * upto(4), sizes++;
      const int w = h == 8 ? 3 : 5;
      std::vector<uint8_t> px(static_cast<size_t>(w) * h * 4);
      std::vector<float> q(h);
      for (uint8_t &p : px)
        p = static_cast<uint8_t>(g());
      for (float &v : q)
        v = upto(9) == 0 ? kp::LineQuality::kNone : 0.01f * static_cast<float>(1 + upto(200));
      if (upto(25) == 0)
        t -= 3;
      const int end = upto(8) == 0 ? upto(h) : h, miss = upto(10) == 0 ? upto(h) : -1; // (broken off there; a strip not given)
      for (int y = 0; y < end;) {
        const int to = std::min(end, y + 1 + upto(5));
        if (miss < y || miss >= to)
          for (kp::FieldMerge *x : m)
            x->strip(0, kp::Frame{px.data(), w, h, y, to, kp::LineTimes{t + 1e-3 * y, t + 1e-3 * (to - 1)}}, q);
        y = to, strips++;
      }
      if (upto(9) == 0)
        for (kp::FieldMerge *x : m)
          x->none(0, t + 0.015);
      if (upto(40) == 0)
        for (kp::FieldMerge *x : m)
          x->leave(0);
    }
    CHECK(got[0].size() > 300 && got[0] == got[1]);
  }
  CHECK(sizes > 100 && strips > 10000);
}

int main() {
  test_field_merge();
  test_field_merge_one();
  test_field_merge_strips();
  test_field_merge_clock_back();
  test_line_quality();
  return g_fail ? 1 : 0;
}
