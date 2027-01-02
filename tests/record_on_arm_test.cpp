// SPDX-License-Identifier: GPL-2.0-only
// Record on arm (src/record_on_arm.h), with a made-up recorder: it records from arming to 3 s after disarming, leaves alone what was begun or ended by
// hand, goes on over a lost link for a minute, and over a switch between Analog and Digital.
#include "../src/record_on_arm.h"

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
  fpv::RecordOnArm r;
  bool wanted = true, on = false;
  int pressed = 0;
  double t = 1000;
  void run(std::optional<bool> armed, double seconds) { // 40 times a second, as the overlay
    for (const double end = t + seconds; t < end; t += 0.025)
      if (r.step(wanted, armed, on, t))
        on = !on, pressed++;
  }
};
constexpr std::optional<bool> kNothing;

int main() {
  { // a flight; then the next one
    Bench b;
    b.run(kNothing, 5), b.run(false, 5);
    CHECK(b.pressed == 0);
    for (int flight = 1; flight <= 2; flight++) {
      b.run(true, 0.05);
      CHECK(b.on && b.pressed == 2 * flight - 1);
      b.run(true, 300), b.run(false, 2.8);
      CHECK(b.on && b.pressed == 2 * flight - 1);
      b.run(false, 0.4);
      CHECK(!b.on && b.pressed == 2 * flight);
      b.run(false, 100);
      CHECK(!b.on && b.pressed == 2 * flight);
    }
  }
  { // armed again at once (turtle mode): one recording
    Bench b;
    b.run(true, 10), b.run(false, 2), b.run(true, 10), b.run(false, 2), b.run(true, 1);
    CHECK(b.on && b.pressed == 1);
  }
  { // begun by hand before: it is not ended
    Bench b;
    b.run(false, 1), b.on = true, b.run(true, 10), b.run(false, 20);
    CHECK(b.on && b.pressed == 0);
  }
  { // ended by hand in flight (or the disk is full): not begun again, before the next arming; begun again by hand: left alone
    Bench b;
    b.run(true, 10), b.on = false, b.run(true, 10);
    CHECK(!b.on && b.pressed == 1);
    b.on = true, b.run(true, 1), b.run(false, 10);
    CHECK(b.on && b.pressed == 1);
    b.on = false, b.run(false, 1), b.run(true, 1);
    CHECK(b.on && b.pressed == 2);
  }
  { // ended by hand, then begun by hand, between two looks: nothing to tell it by, but never begun twice
    Bench b;
    b.run(true, 1), b.run(true, 1);
    CHECK(b.on && b.pressed == 1);
  }
  { // the link lost in flight: it goes on, and ends after a minute; heard again, still armed: another one
    Bench b;
    b.run(true, 10), b.run(kNothing, 50);
    CHECK(b.on);
    b.run(true, 1), b.run(kNothing, 59);
    CHECK(b.on && b.pressed == 1);
    b.run(kNothing, 2);
    CHECK(!b.on && b.pressed == 2);
    b.run(true, 1);
    CHECK(b.on && b.pressed == 3);
    // ... lost, and down when it is back
    b.run(kNothing, 30), b.run(false, 2);
    CHECK(b.on);
    b.run(false, 2);
    CHECK(!b.on);
  }
  { // ended by hand in flight, and the link lost for long: still none when it is heard again, armed; the next flight: one
    Bench b;
    b.run(true, 10), b.on = false, b.run(true, 1), b.run(kNothing, 300), b.run(true, 10);
    CHECK(!b.on && b.pressed == 1);
    b.run(false, 1), b.run(kNothing, 10), b.run(true, 1); // (the radio switched off just after the landing)
    CHECK(b.on && b.pressed == 2);
  }
  { // lost within the 3 s after disarming, as the radio is switched off: it ends all the same
    Bench b;
    b.run(true, 10), b.run(false, 1), b.run(kNothing, 3);
    CHECK(!b.on && b.pressed == 2);
  }
  { // Analog/Digital in flight ends the recording: another one, once the link is heard again; on the ground by then: none
    Bench b;
    b.run(true, 10), b.on = false, b.r.cut(), b.run(kNothing, 4);
    CHECK(!b.on);
    b.run(true, 1);
    CHECK(b.on && b.pressed == 2);
    b.on = false, b.r.cut(), b.run(kNothing, 4), b.run(false, 10);
    CHECK(!b.on && b.pressed == 2);
  }
  { // ... ended by hand before the switch: still none
    Bench b;
    b.run(true, 10), b.on = false, b.run(true, 1), b.r.cut(), b.run(kNothing, 4), b.run(true, 5);
    CHECK(!b.on && b.pressed == 1);
  }
  { // ... at once after it began
    Bench b;
    b.run(false, 1);
    CHECK(b.r.step(true, true, false, b.t));
    b.r.cut(), b.run(true, 1);
    CHECK(b.on && b.pressed == 1);
  }
  { // ... begun by hand before: another one all the same, which ends as any
    Bench b;
    b.on = true, b.run(true, 10), b.on = false, b.r.cut(), b.run(true, 1);
    CHECK(b.on && b.pressed == 1);
    b.run(false, 4);
    CHECK(!b.on && b.pressed == 2);
  }
  { // off: nothing. Switched on in flight: it begins; switched off: what runs is the pilot's to end
    Bench b;
    b.wanted = false, b.run(true, 10);
    CHECK(b.pressed == 0);
    b.wanted = true, b.run(true, 1);
    CHECK(b.on);
    b.wanted = false, b.run(true, 1), b.run(false, 10);
    CHECK(b.on && b.pressed == 1);
  }
  std::printf(g_fail ? "%d failed\n" : "ok\n", g_fail);
  return g_fail ? 1 : 0;
}
