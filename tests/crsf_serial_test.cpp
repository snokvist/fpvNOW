// SPDX-License-Identifier: GPL-2.0-only
// A receiver on a serial port (src/crsf_serial.h), by its bytes: its frames, and when its sticks count.
#include <fcntl.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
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

struct Pty {
  int master = posix_openpt(O_RDWR | O_NOCTTY | O_NONBLOCK), slave = -1;
  std::string name;
  Pty() {
    grantpt(master), unlockpt(master), name = ptsname(master), slave = open(name.c_str(), O_RDWR | O_NOCTTY);
    termios2 t{}; // (a pseudo-terminal answers by itself before it is opened, too: not a serial port)
    ioctl(slave, TCGETS2, &t), t.c_lflag &= ~static_cast<tcflag_t>(ECHO), ioctl(slave, TCSETS2, &t);
  }
  ~Pty() { hang_up(), close(slave); }
  void hang_up() {
    if (master >= 0)
      close(master);
    master = -1;
  }
  void say(const Bytes &b) { CHECK(write(master, b.data(), b.size()) == static_cast<ssize_t>(b.size())); }
  bool nothing() {
    char c;
    return read(master, &c, 1) < 0;
  }
};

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
  { // lost: at once, not a second later
    Port p;
    p.in(linked(100)), p.in(sticks(992, 992, 172, 992, false));
    p.t += 0.1;
    p.in(linked(0)), p.in(sticks(1811, 992, 172, 992, false));
    CHECK(p.link().sticks[0] == 511 && !p.link().heard);
  }
  { // on ports of its own (two pairs of pseudo-terminals): found, lost, kept while silent, given up when gone, left as they were
    Pty a, b;
    std::vector<std::string> there{a.name, b.name};
    termios2 t{};
    ioctl(b.slave, TCGETS2, &t);
    const auto flags = t.c_lflag;
    const auto speed = t.c_ospeed;
    double now = 100;
    {
      fpv::CrsfSerial c([&] { return there; });
      const auto run = [&](double s, bool talks) {
        const fpv::ElrsLink *l = nullptr;
        for (const double end = now + s; now < end; now += 0.05) {
          if (talks)
            b.say(linked(100)), b.say(sticks(992, 992, 172, 992, false));
          l = c.read(now);
        }
        return l;
      };
      const fpv::ElrsLink *l = run(4, true);
      CHECK(l && !l->lost && l->sticks[0] == 511 && c.words(now).find("LQ 100%") != std::string::npos);
      CHECK(a.nothing() && b.nothing()); // (nothing written)
      l = run(1.5, false);
      CHECK(l && l->lost && !run(2.5, false));
      l = run(0.5, true); // (its port is still the one that is open)
      CHECK(l && !l->lost && l->sticks[0] == 511);
      there = {a.name}, b.hang_up();
      CHECK(!run(0.2, false));
      a.say(linked(80)), run(1.5, false), a.say(linked(80)), l = run(0.1, false);
      CHECK(l && l->lq == 80);
    }
    ioctl(a.slave, TCGETS2, &t);
    CHECK(t.c_lflag == flags && t.c_ospeed == speed);
  }
  { // one that may not be opened is named
    fpv::CrsfSerial c([] { return std::vector<std::string>{"/dev/mem"}; });
    c.read(100);
    CHECK(geteuid() == 0 || c.words(100) == "No permission to open mem");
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
