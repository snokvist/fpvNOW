// SPDX-License-Identifier: GPL-2.0-only
// Gamepads as keys (src/gamepad.h): a pad's events, and pads that come and go (named pipes in folders of its own)
#include "../src/gamepad.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>

static int g_fail = 0;
#define CHECK(c)                                                 \
  do {                                                           \
    if (!(c)) {                                                  \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);   \
      g_fail++;                                                  \
    }                                                            \
  } while (0)

using Keys = std::vector<unsigned>;

static input_event ev(int type, int code, int value) {
  input_event e{};
  e.type = static_cast<uint16_t>(type), e.code = static_cast<uint16_t>(code), e.value = value;
  return e;
}

struct Bench {
  fpv::PadKeys p;
  double t = 100;
  Keys k;
  Keys in(std::initializer_list<input_event> es) { // one report
    k.clear();
    for (const input_event &e : es)
      p.event(e, t, k);
    p.event(ev(EV_SYN, SYN_REPORT, 0), t, k);
    return k;
  }
  Keys hat(int x, int y) { return in({ev(EV_ABS, ABS_HAT0X, x), ev(EV_ABS, ABS_HAT0Y, y)}); }
  Keys key(int code, int value) { return in({ev(EV_KEY, code, value)}); }
  size_t wait(double s) { // how often it came again
    k.clear();
    for (const double end = t + s; t < end; t += 0.01)
      p.held(t, k);
    return k.size();
  }
};

static void test_keys() {
  Bench b;
  // a D-pad as a hat (Xbox, Steam's) and as buttons
  CHECK(b.hat(0, -1) == Keys{KEY_UP} && b.hat(0, 0).empty() && b.hat(0, 1) == Keys{KEY_DOWN} && b.hat(0, 0).empty());
  CHECK(b.hat(1, 0) == Keys{KEY_RIGHT} && b.hat(0, 0).empty() && b.hat(-1, 0) == Keys{KEY_LEFT} && b.hat(0, 0).empty());
  CHECK(b.key(BTN_DPAD_UP, 1) == Keys{KEY_UP} && b.key(BTN_DPAD_UP, 0).empty() && b.key(BTN_DPAD_RIGHT, 1) == Keys{KEY_RIGHT} && b.key(BTN_DPAD_RIGHT, 0).empty());
  CHECK(b.key(BTN_SOUTH, 1) == Keys{KEY_ENTER} && b.key(BTN_EAST, 1) == Keys{KEY_LEFT} && b.key(BTN_START, 1) == Keys{KEY_M});
  // nothing else: other buttons, sticks, a button let go or held
  CHECK(b.key(BTN_MODE, 1).empty() && b.key(BTN_NORTH, 1).empty() && b.in({ev(EV_ABS, ABS_Y, -32768)}).empty() && b.key(BTN_SOUTH, 0).empty() && b.key(BTN_SOUTH, 2).empty());
  // a corner is no step, also not on the way back from it
  CHECK(b.hat(1, 1).empty() && b.hat(1, 0).empty() && b.hat(0, 0).empty() && b.hat(-1, -1).empty() && b.hat(0, -1).empty() && b.wait(2) == 0 && b.hat(0, 0).empty());
  // held: up and down only; not in a corner, but on when it is back
  b.hat(1, 0);
  CHECK(b.wait(2) == 0);
  b.hat(0, 0), b.hat(0, 1);
  CHECK(b.wait(0.35) == 0 && b.wait(1) > 7);
  CHECK(b.hat(1, 1).empty() && b.wait(1) == 0 && b.hat(0, 1).empty() && b.wait(1) > 7);
  // ... and no more once let go, a button is pressed, or events were lost
  b.hat(0, 0);
  CHECK(b.wait(2) == 0);
  b.key(BTN_DPAD_DOWN, 1), b.key(BTN_SOUTH, 1);
  CHECK(b.wait(2) == 0);
  b.key(BTN_DPAD_DOWN, 0), b.hat(0, -1), b.p.event(ev(EV_SYN, SYN_DROPPED, 0), b.t, b.k);
  CHECK(b.wait(2) == 0);
}

struct Pads {
  std::string at = "/tmp/fpvnow-gamepad-XXXXXX", dev, sys;
  Pads() {
    if (!mkdtemp(at.data()))
      std::abort();
    dev = at + "/dev/", sys = at + "/sys/";
    mkdir(dev.c_str(), 0700), mkdir(sys.c_str(), 0700);
  }
  ~Pads() { std::filesystem::remove_all(at); }
  // an Xbox pad's keys and axes, as the kernel lists them; returns the end to write events to
  int plug(const std::string &name, const char *vendor = "045e", const char *product = "028e", const char *key = "7cdb000000000000 0 0 0 0", const char *abs = "3003f",
           mode_t mode = 0600) {
    const std::string d = sys + name + "/device/";
    std::filesystem::create_directories(d + "capabilities"), std::filesystem::create_directories(d + "id");
    std::ofstream(d + "capabilities/key") << key << "\n", std::ofstream(d + "capabilities/abs") << abs << "\n";
    std::ofstream(d + "id/vendor") << vendor << "\n", std::ofstream(d + "id/product") << product << "\n";
    mkfifo((dev + name).c_str(), 0600);
    const int fd = open((dev + name).c_str(), O_RDWR | O_NONBLOCK);
    chmod((dev + name).c_str(), mode);
    return fd;
  }
  void unplug(const std::string &name, int fd) { unlink((dev + name).c_str()), close(fd); }
  static void press(int fd, int code) {
    for (const int v : {1, 0})
      for (const input_event &e : {ev(EV_KEY, code, v), ev(EV_SYN, SYN_REPORT, 0)})
        CHECK(write(fd, &e, sizeof e) == sizeof e);
  }
};

static void test_pads() {
  Pads p;
  const int first = p.plug("event3"), radio = p.plug("event4", "1209", "4f54", "ffffff000000000000 0 0", "ff"), keyboard = p.plug("event5", "0001", "0001", "402000000 3803078f800d001 feffffdfffefffff fffffffffffffffe", "0");
  fpv::Gamepad g(p.dev, p.sys);
  double t = 100;
  const auto read = [&](bool active = true) { return g.read(t += 0.02, active); };
  const auto opened = [&](int fd) { // (what is written is read: somebody has it)
    Pads::press(fd, BTN_SOUTH), read(), read();
    input_event e;
    return ::read(fd, &e, sizeof e) < 0;
  };
  // the first press after the window got the keyboard was for another
  Pads::press(first, BTN_SOUTH);
  CHECK(read().empty());
  Pads::press(first, BTN_SOUTH);
  CHECK(read() == Keys{KEY_ENTER} && read().empty());
  Pads::press(first, BTN_SOUTH);
  CHECK(read(false).empty() && read().empty() && read().empty());
  CHECK(opened(first) && !opened(radio) && !opened(keyboard)); // (an EdgeTX radio: buttons, no hat; neither is even opened)
  // one more, which may be opened only later
  const int second = p.plug("event7", "045e", "028e", "7cdb000000000000 0 0 0 0", "3003f", 0);
  read(), Pads::press(second, BTN_START);
  CHECK(geteuid() == 0 || read().empty());
  chmod((p.dev + "event7").c_str(), 0600), read();
  CHECK(read() == Keys{KEY_M});
  // Steam's: only that; the others again when it goes
  const int steam = p.plug("event9", "28de", "11ff");
  read();
  for (const int fd : {first, second, steam})
    Pads::press(fd, BTN_SOUTH);
  CHECK(read() == Keys{KEY_ENTER});
  p.unplug("event9", steam), read();
  Pads::press(first, BTN_SOUTH);
  CHECK(read() == Keys{KEY_ENTER});
  // back under its old name at once
  p.unplug("event3", first);
  const int again = p.plug("event3");
  read(), Pads::press(again, BTN_START);
  CHECK(read() == Keys{KEY_M});
  for (const int fd : {again, second, radio, keyboard})
    close(fd);
  read();
  fpv::Gamepad none(p.at + "/nothing/", p.sys);
  CHECK(none.read(1, true).empty() && none.read(2, true).empty());
}

int main() {
  test_keys(), test_pads();
  return g_fail ? 1 : 0;
}
