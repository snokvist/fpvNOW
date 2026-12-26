// SPDX-License-Identifier: GPL-2.0-only
// A gamepad's events as keys (src/gamepad.h). Which devices are gamepads needs /dev/uinput: tried by hand.
#include "../src/gamepad.h"

#include <cstdint>
#include <cstdio>

static int g_fail = 0;
#define CHECK(c)                                                 \
  do {                                                           \
    if (!(c)) {                                                  \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);   \
      g_fail++;                                                  \
    }                                                            \
  } while (0)

struct Bench {
  fpv::PadKeys p;
  double t = 100;
  using Keys = std::vector<unsigned>;
  Keys ev(int type, int code, int value) {
    Keys k;
    input_event e{};
    e.type = static_cast<uint16_t>(type), e.code = static_cast<uint16_t>(code), e.value = value;
    p.event(e, t, k);
    return k;
  }
  size_t wait(double s) { // how often it came again
    Keys k;
    for (const double end = t + s; t < end; t += 0.01)
      p.held(t, k);
    return k.size();
  }
};

int main() {
  using Keys = Bench::Keys;
  Bench b;
  // a D-pad as a hat (Xbox, Steam's) and as buttons
  CHECK(b.ev(EV_ABS, ABS_HAT0Y, -1) == Keys{KEY_UP} && b.ev(EV_ABS, ABS_HAT0Y, 0).empty());
  CHECK(b.ev(EV_ABS, ABS_HAT0Y, 1) == Keys{KEY_DOWN} && b.ev(EV_ABS, ABS_HAT0Y, 0).empty());
  CHECK(b.ev(EV_ABS, ABS_HAT0X, 1) == Keys{KEY_RIGHT} && b.ev(EV_ABS, ABS_HAT0X, -1) == Keys{KEY_LEFT});
  CHECK(b.ev(EV_KEY, BTN_DPAD_UP, 1) == Keys{KEY_UP} && b.ev(EV_KEY, BTN_DPAD_UP, 0).empty() && b.ev(EV_KEY, BTN_DPAD_RIGHT, 1) == Keys{KEY_RIGHT});
  CHECK(b.ev(EV_KEY, BTN_SOUTH, 1) == Keys{KEY_ENTER} && b.ev(EV_KEY, BTN_EAST, 1) == Keys{KEY_LEFT} && b.ev(EV_KEY, BTN_START, 1) == Keys{KEY_M});
  // nothing else: other buttons, sticks, triggers, a button let go
  CHECK(b.ev(EV_KEY, BTN_MODE, 1).empty() && b.ev(EV_KEY, BTN_NORTH, 1).empty() && b.ev(EV_ABS, ABS_Y, -32768).empty() && b.ev(EV_KEY, BTN_SOUTH, 0).empty());
  // held: up and down only, and no more once let go, another is pressed, or events were lost
  CHECK(b.wait(2) == 0);
  b.ev(EV_ABS, ABS_HAT0Y, 1);
  CHECK(b.wait(0.35) == 0 && b.wait(1) > 7);
  b.ev(EV_ABS, ABS_HAT0Y, 0);
  CHECK(b.wait(2) == 0);
  b.ev(EV_KEY, BTN_DPAD_DOWN, 1), b.ev(EV_KEY, BTN_SOUTH, 1);
  CHECK(b.wait(2) == 0);
  b.ev(EV_ABS, ABS_HAT0Y, -1), b.ev(EV_SYN, SYN_DROPPED, 0);
  CHECK(b.wait(2) == 0);
  b.ev(EV_KEY, BTN_SOUTH, 1), b.ev(EV_KEY, BTN_SOUTH, 0);
  CHECK(b.wait(2) == 0);
  return g_fail ? 1 : 0;
}
