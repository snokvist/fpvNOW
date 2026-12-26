// SPDX-License-Identifier: GPL-2.0-only
// A receiver on a serial port (src/crsf_serial.h), by its bytes: its frames, and when its sticks count.
#include <cstdio>
#include <string>

#include "../src/crsf_serial.h"
#include "../src/decode.h"
#include "../src/stick_nav.h"

namespace fpv {
double now_s() { return 1000; }
} // namespace fpv

static int g_fail = 0;
#define CHECK(c)                                                 \
  do {                                                           \
    if (!(c)) {                                                  \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);   \
      g_fail++;                                                  \
    }                                                            \
  } while (0)

using Bytes = std::vector<uint8_t>;

static Bytes frame(uint8_t type, const Bytes &payload) {
  Bytes f{0xC8, static_cast<uint8_t>(payload.size() + 2), type};
  f.insert(f.end(), payload.begin(), payload.end());
  f.push_back(fpv::crsf_crc(f.data() + 2, f.size() - 2));
  return f;
}

static Bytes sticks(int roll, int pitch, int throttle, int yaw, bool arm) {
  const int ch[16] = {roll, pitch, throttle, yaw, arm ? 1792 : 191, 992, 992, 992, 992, 992, 992, 992, 992, 992, 1811, 1811};
  Bytes d(22);
  for (size_t c = 0; c < 16; c++)
    for (size_t b = 0; b < 11; b++)
      if (ch[c] >> b & 1)
        d[(11 * c + b) / 8] |= static_cast<uint8_t>(1 << (11 * c + b) % 8);
  return frame(0x16, d);
}

static Bytes linked(uint8_t lq) { return frame(0x14, {40, 0, lq, 12, 0, 5, 2, 0, 0, 0}); }

struct Port {
  fpv::CrsfSerial c;
  double t = 1000;
  void in(const Bytes &b) { c.take(b.data(), b.size(), t); }
  const fpv::ElrsLink &link() { return c.link(); }
};

int main() {
  { // whole, in pieces, after noise, two at once; a wrong one is left out
    Port p;
    p.in(linked(100));
    CHECK(p.link().lq == 100 && p.link().dbm == -40 && p.link().heard);
    p.in(sticks(992, 172, 1811, 992, false));
    CHECK(p.link().sticks[0] == 511 && p.link().sticks[1] == 0 && p.link().sticks[2] == 1023 && p.link().arm == 0);
    for (const uint8_t b : sticks(172, 992, 172, 992, true))
      p.in({b});
    CHECK(p.link().sticks[0] == 0 && p.link().arm == 1);
    Bytes two{0xC8, 0x18, 0x16, 1, 2, 0xC8, 5, 7}; // (an 0xC8 of no frame, too)
    for (int i = 0; i < 2; i++) {
      const Bytes f = sticks(1811, 992, 172, 992, false);
      two.insert(two.end(), f.begin(), f.end());
    }
    p.in(two);
    CHECK(p.link().sticks[0] == 1023 && p.link().arm == 0);
    Bytes wrong = sticks(172, 172, 172, 172, false);
    wrong[8] ^= 4;
    p.in(wrong);
    CHECK(p.link().sticks[0] == 1023);
  }
  { // sticks count only while the receiver says that it hears its transmitter: not its failsafe's, not a headtracker's put in for them
    Port p;
    p.in(sticks(992, 992, 172, 992, false));
    CHECK(p.link().sticks[0] == -1);
    p.in(linked(0)), p.in(sticks(992, 992, 172, 992, false));
    CHECK(p.link().sticks[0] == -1);
    p.in(linked(90)), p.in(sticks(992, 992, 172, 992, false));
    CHECK(p.link().sticks[0] == 511);
    p.t += 1.5;
    p.in(sticks(172, 172, 172, 992, false));
    CHECK(p.link().sticks[0] == 511 && p.link().sticks_at == 1000);
  }
  { // through the rules of stick control: throttle low for 5 s first (it has no flight mode), and nothing while armed
    Port p;
    fpv::StickNav nav;
    std::string got;
    const auto hold = [&](int roll, int pitch, bool arm, double s) {
      got.clear();
      for (const double end = p.t + s; p.t < end; p.t += 0.025) {
        p.in(linked(100)), p.in(sticks(roll, pitch, 172, 992, arm));
        if (const auto n = nav.step(&p.link(), p.t))
          got += "UDSBOC"[static_cast<int>(*n)];
      }
      return got;
    };
    CHECK(hold(172, 172, false, 4).empty() && hold(992, 992, false, 2).empty() && hold(172, 172, false, 1.3) == "O");
    CHECK(hold(992, 992, true, 0.5) == "C" && hold(172, 172, true, 8).empty());
  }
  return g_fail ? 1 : 0;
}
