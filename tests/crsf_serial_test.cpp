// SPDX-License-Identifier: GPL-2.0-only
// A receiver on a serial port (src/crsf_serial.h), by its bytes: its frames, and when its sticks count.
#include <fcntl.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

#include "../src/crsf_serial.h"
#include "../src/decode.h"
#include "../src/stick_nav.h"
#include "../src/uart_sticks.h"

namespace fpv {
std::atomic<double> g_now = 1000; // (0: the real time)
std::atomic<double> g_set = 0; // ... the computer's clock is set by so much
double now_s() { return g_now > 0 ? g_now.load() : g_set + std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count(); }
double boot_s() { return g_now > 0 ? g_now.load() : std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
const char *raise_priority() { return ""; }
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

static Bytes sticks(int roll, int pitch, int throttle, int yaw, bool arm, int ch5 = -1, int ch14 = 992) {
  const int ch[16] = {roll, pitch, throttle, yaw, ch5 >= 0 ? ch5 : arm ? 1792 : 191, 992, 992, 992, 992, 992, 992, 992, 992, ch14, 1811, 1811};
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
    Bytes cut{0xC8, 0x18, 0x16, 1, 2, 3}; // (the start of one, then a whole one)
    const Bytes whole = sticks(172, 992, 172, 992, false);
    cut.insert(cut.end(), whole.begin(), whole.end());
    p.in(cut), p.in(Bytes(30, 0));
    CHECK(p.link().sticks[0] == 0);
    p.in(frame(0x14, {40, 0, 0}));
    CHECK(p.link().lq == 100); // (too short for link statistics)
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
    ioctl(b.slave, TCGETS2, &t), t.c_cflag |= HUPCL, ioctl(a.slave, TCSETS2, &t), ioctl(b.slave, TCSETS2, &t);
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
      CHECK(l && l->lost && c.words(now).find("does not hear") != std::string::npos);
      // still that one a long time later, also when another program has changed its speed
      ioctl(b.slave, TCGETS2, &t), t.c_cflag = CS8 | CREAD | B9600, t.c_lflag |= ICANON, ioctl(b.slave, TCSETS2, &t);
      a.say(linked(100));
      l = run(20, false);
      CHECK(l && l->lost);
      ioctl(b.slave, TCGETS2, &t);
      CHECK(t.c_ospeed == 420000 && !(t.c_lflag & ICANON) && !(t.c_cflag & HUPCL));
      l = run(0.5, true); // (its port is still the one that is open)
      CHECK(l && !l->lost && l->sticks[0] == 511);
      there = {a.name}, b.hang_up();
      CHECK(!run(0.2, false));
      a.say(linked(70)), run(1.6, false), a.say(linked(80)), l = run(0.1, false);
      CHECK(l && l->lq == 80);
    }
    ioctl(a.slave, TCGETS2, &t);
    CHECK(t.c_lflag == flags && t.c_ospeed == speed && !(t.c_cflag & HUPCL)); // (HUPCL would reset some boards at the close)
  }
  { // a port another program left raw at the right speed, but so that an empty read is as one unplugged
    Pty a;
    termios2 t{};
    ioctl(a.slave, TCGETS2, &t);
    t.c_iflag = t.c_oflag = t.c_lflag = 0, t.c_cflag = CS8 | CREAD | CLOCAL | BOTHER, t.c_ispeed = t.c_ospeed = 420000, t.c_cc[VMIN] = t.c_cc[VTIME] = 0;
    ioctl(a.slave, TCSETS2, &t);
    fpv::CrsfSerial c([&] { return std::vector<std::string>{a.name}; });
    int found = 0;
    for (int k = 0; k < 200; k++) {
      if (k % 4 == 0)
        a.say(linked(90));
      found += c.read(100 + k * 0.025) != nullptr;
    }
    CHECK(found > 180);
  }
  { // a receiver without its radio does not keep the next port from being tried
    Pty a, b;
    fpv::CrsfSerial c([&] { return std::vector<std::string>{a.name, b.name}; });
    const fpv::ElrsLink *l = nullptr;
    for (double now = 100; now < 104; now += 0.05)
      a.say(linked(0)), b.say(linked(90)), l = c.read(now);
    CHECK(l && l->lq == 90);
  }
  { // nobody read for a while (the window stood still): what waited is old, and what the sticks did meanwhile nobody saw
    Pty a;
    fpv::CrsfSerial c([&] { return std::vector<std::string>{a.name}; });
    fpv::StickNav nav;
    double now = 100;
    std::string got;
    const auto hold = [&](int roll, int pitch, int throttle, bool arm, double s, bool reads = true) {
      got.clear();
      for (const double end = now + s; now < end; now += 0.025) {
        a.say(linked(100)), a.say(sticks(roll, pitch, throttle, 992, arm));
        if (reads)
          if (const auto n = nav.step(c.read(now), now))
            got += "UDSBOC"[static_cast<int>(*n)];
      }
      return got;
    };
    CHECK(hold(992, 992, 172, false, 8).empty() && hold(1811, 992, 172, false, 0.3) == "S" && hold(992, 992, 172, false, 0.5).empty());
    hold(1811, 992, 172, false, 0.4, false), hold(992, 992, 1500, true, 1, false); // (roll right, then armed: all of it waits)
    for (double end = now + 0.4; now < end; now += 0.025) { // (nothing new comes: the old is not taken for it)
      const fpv::ElrsLink *l = c.read(now);
      CHECK(l && l->sticks[0] < 0 && l->lost);
    }
    a.say(linked(100)), a.say(sticks(992, 992, 1500, 992, true));
    const fpv::ElrsLink *l = c.read(now += 0.025);
    CHECK(l && l->sticks[0] == 511 && l->steady[0] < 0); // (three new ones first: none from before among them)
    CHECK(hold(992, 992, 1500, true, 2) == "C"); // (armed meanwhile: the menu goes)
    CHECK(hold(992, 992, 172, false, 6).empty() && hold(1811, 992, 172, false, 0.3) == "S" && hold(992, 992, 172, false, 0.5).empty());
    hold(992, 992, 1500, false, 1, false); // (throttle up meanwhile: 5 s anew)
    CHECK(hold(992, 992, 172, false, 1).empty() && hold(1811, 992, 172, false, 3).empty());
    CHECK(hold(992, 992, 172, false, 6).empty());
    now += 1000; // (the clock was set, on and back)
    CHECK(hold(992, 992, 172, false, 1).empty() && hold(1811, 992, 172, false, 3).empty());
    now -= 5000;
    CHECK(hold(992, 992, 172, false, 1).empty() && hold(1811, 992, 172, false, 3).empty());
  }
  { // disarmed only right at channel 5's low end, and with channel 14 not on
    Port p;
    p.in(linked(100));
    const auto arm = [&](int ch5, int ch14) { return p.in(sticks(992, 992, 172, 992, false, ch5, ch14)), p.link().arm; };
    CHECK(arm(191, 992) == 0 && arm(172, 191) == 0 && arm(400, 992) == 1 && arm(992, 992) == 1 && arm(1792, 992) == 1 && arm(191, 1792) == 1);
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
  { // it goes on while the window stands still (Analog/Digital switched): the 5 s do not start again, and no old step is carried out
    Pty a;
    fpv::UartSticks u([&] { return std::vector<std::string>{a.name}; }, false);
    double now = 100;
    // the sticks so for s seconds, the window asking or not: the steps it got
    const auto hold = [&](int roll, int throttle, bool arm, double s, bool asks = true) {
      std::string got;
      for (const double end = now + s; now < end - 1e-9; now += 0.025) {
        a.say(linked(100)), a.say(sticks(roll, 992, throttle, 992, arm)), u.tick(now);
        if (asks)
          if (const auto n = u.look(now).nav)
            got += "UDSBOC"[static_cast<int>(*n)];
      }
      return got;
    };
    u.set(true, true);
    CHECK(hold(992, 172, false, 1).empty() && u.look(now).link && u.look(now).wait == 5);
    CHECK(hold(992, 172, false, 6).empty() && u.look(now).wait == 0 && hold(1811, 172, false, 0.3) == "S" && hold(992, 172, false, 0.3).empty());
    CHECK(hold(992, 172, false, 3, false).empty() && u.look(now).wait == 0 && hold(1811, 172, false, 0.3) == "S" && hold(992, 172, false, 0.3).empty());
    hold(1811, 172, false, 0.5, false), hold(992, 172, false, 0.5, false); // (Select while it stood still)
    CHECK(hold(992, 172, false, 0.5).empty());
    hold(992, 1000, false, 0.5, false), hold(992, 172, false, 0.5, false); // (the throttle was up meanwhile)
    CHECK(u.look(now).wait == 5 && hold(1811, 172, false, 1).empty() && hold(992, 172, false, 6).empty());
    hold(992, 172, true, 1, false), hold(992, 172, false, 6, false), hold(1811, 172, false, 0.3, false); // (armed meanwhile, disarmed, a Select: the menu goes all the same)
    hold(992, 172, false, 0.3, false);
    CHECK(hold(992, 172, false, 0.1) == "C" && hold(1811, 172, false, 0.3) == "S" && hold(992, 172, false, 0.3).empty());
    const auto up = [&] { a.say(linked(100)), a.say(sticks(992, 1811, 172, 992, false)), a.say(sticks(992, 1811, 172, 992, false)), a.say(sticks(992, 1811, 172, 992, false)), u.tick(now); };
    up();
    CHECK(u.look(now - 0.001).nav == fpv::Nav::Up); // (asked with a time from just before)
    CHECK(hold(992, 172, false, 0.3).empty());
    up();
    CHECK(!u.look(now + 0.2).nav && hold(992, 172, false, 0.3).empty()); // (old)
    up();
    CHECK(!u.look(now - 50).nav && hold(992, 172, false, 0.3).empty()); // (the clock was set back)
    up(), u.set(true, false), u.tick(now), up();
    CHECK(!u.look(now).nav && u.look(now).wait == 0 && u.look(now).link); // (stick control off: its figures stay)
    u.set(true, true); // (... and on: from the start)
    CHECK(hold(992, 172, false, 0.5).empty() && u.look(now).wait == 5);
    u.set(false, false), u.tick(now);
    CHECK(!u.look(now).link && u.look(now).wait == 0);
    u.set(true, true); // (its port was given back: looked for anew)
    CHECK(u.look(now).words.rfind("Looking", 0) == 0);
  }
  { // all 16 channels passed on, each packet; not the failsafe's, but that it is one: at once, then ten times a second
    Pty a;
    fpv::g_now = 0;
    std::mutex m;
    std::vector<std::pair<double, fpv::RcChannels>> got;
    fpv::UartSticks u([&] { return std::vector<std::string>{a.name}; }, true);
    u.pass_on([&](const fpv::RcChannels &c) { const std::lock_guard l(m); got.push_back({fpv::now_s(), c}); });
    const auto count = [&](bool heard) { const std::lock_guard l(m); return std::count_if(got.begin(), got.end(), [&](const auto &g) { return g.second.heard == heard; }); };
    const auto clear = [&] { const std::lock_guard l(m); got.clear(); };
    const auto wait = [](int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); };
    u.set(true, false);
    for (int k = 0; k < 150 && count(true) == 0; k++)
      a.say(linked(88)), a.say(sticks(300, 992, 172, 992, true)), wait(20);
    CHECK(count(true) > 0);
    wait(60), clear();
    int slow = 0;
    for (int k = 0; k < 50; k++) {
      const double t = fpv::now_s();
      a.say(sticks(300 + k, 1000, 172, 1700, true)), wait(7);
      const std::lock_guard l(m);
      if (got.size() == static_cast<size_t>(k + 1))
        slow += got.back().first - t > 0.005;
      else
        slow++;
    }
    wait(100);
    CHECK(count(true) == 50 && slow < 15); // (as they come, not at the next of 40 looks a second)
    {
      const std::lock_guard l(m);
      const fpv::RcChannels &c = got.back().second;
      CHECK(c.heard && c.ch[0] == 349 && c.ch[1] == 1000 && c.ch[3] == 1700 && c.ch[4] == 1792 && c.ch[13] == 992 && c.ch[15] == 1811 && c.lq == 88 && c.dbm == -40);
    }
    clear();
    for (double by : {2.0, 1.8, -3600.0, 0.0}) { // the computer's clock is set, on or back: the radio stays heard, and no packet is left out
      fpv::g_set = by;
      for (int k = 0; k < 10; k++)
        a.say(linked(88)), a.say(sticks(300, 992, 172, 992, true)), wait(10);
    }
    wait(60);
    CHECK(count(true) == 40 && count(false) == 0);
    clear(), a.say(linked(0)), a.say(sticks(992, 992, 1000, 992, true)), wait(450);
    CHECK(count(true) == 0 && count(false) >= 3 && count(false) <= 6);
    u.pass_on({}), clear(), a.say(linked(90)), a.say(sticks(992, 992, 1000, 992, true)), wait(60);
    CHECK(count(true) + count(false) == 0);
    fpv::g_now = 1000;
  }
  fpv::UartSticks([] { return std::vector<std::string>{}; }, true); // (never switched on: it ends, too)
  { // by its thread: found, off and on again, and the end while it runs
    Pty a;
    fpv::g_now = 0;
    fpv::UartSticks u([&] { return std::vector<std::string>{a.name}; }, true);
    const auto found = [&] {
      for (int k = 0; k < 150; k++) {
        a.say(linked(100)), a.say(sticks(992, 992, 172, 992, false)), std::this_thread::sleep_for(std::chrono::milliseconds(20));
        if (const auto s = u.look(fpv::boot_s()); s.link && s.wait == 5)
          return true;
      }
      return false;
    };
    u.set(true, true);
    CHECK(!u.look(fpv::boot_s()).words.empty() && found());
    u.set(false, false);
    CHECK(!u.look(fpv::boot_s()).link);
    std::this_thread::sleep_for(std::chrono::milliseconds(100)); // (it sleeps by now)
    u.set(true, true);
    CHECK(found());
  }
  fpv::g_now = 1000;
  { // the ports: not the Steam Deck's own controller
    namespace fs = std::filesystem;
    std::string dir = (fs::temp_directory_path() / "crsf_serial_test.XXXXXX").string();
    CHECK(mkdtemp(dir.data()));
    fs::create_directories(dir + "/dev"), fs::create_directories(dir + "/sys");
    for (const auto &[name, vendor] : {std::pair{"ttyACM0", "28de"}, {"ttyACM1", "303a"}, {"ttyUSB0", ""}, {"ttyS0", ""}}) {
      const std::string usb = dir + "/usb-" + name; // (as in /sys: "device" points to the interface, below the device)
      fs::create_directories(usb + "/if"), fs::create_directories(dir + "/sys/" + name);
      fs::create_directory_symlink(usb + "/if", dir + "/sys/" + name + "/device");
      std::ofstream(dir + "/dev/" + name).close();
      if (*vendor)
        std::ofstream(usb + "/idVendor") << vendor << "\n";
    }
    const auto v = fpv::CrsfSerial::ports(dir + "/dev/", dir + "/sys/");
    CHECK(v.size() == 2 && v[0] == dir + "/dev/ttyACM1" && v[1] == dir + "/dev/ttyUSB0");
    fs::remove_all(dir);
  }
  return g_fail ? 1 : 0;
}
