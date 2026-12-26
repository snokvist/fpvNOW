// SPDX-License-Identifier: GPL-2.0-only
// A radio's sticks through the menu (src/stick_nav.h): the steps, and what must give none.
#include <cstdio>
#include <string>
#include <vector>

#include "../src/stick_nav.h"

static int g_fail = 0;
#define CHECK(c)                                                 \
  do {                                                           \
    if (!(c)) {                                                  \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);   \
      g_fail++;                                                  \
    }                                                            \
  } while (0)

using fpv::Nav;

struct Radio {
  fpv::StickNav nav;
  fpv::ElrsLink l;
  double t = 1000;
  bool silent = false;
  Radio() { l.steady_arm = 0; }
  // the sticks so for s seconds: the steps it gave (U D S B T C)
  std::string hold(int roll, int pitch, int throttle, int yaw, double s) {
    std::string got;
    for (const double end = t + s; t < end - 1e-9; t += 0.025) {
      const int v[4] = {roll, pitch, throttle, yaw};
      for (int i = 0; i < 4; i++)
        l.steady[i] = v[i];
      if (!silent)
        l.sticks_at = t;
      if (l.mode_at > 0 && !silent)
        l.mode_at = t;
      if (const auto n = nav.step(&l, t))
        got += "UDSBTC"[static_cast<int>(*n)];
    }
    return got;
  }
  std::string rest(double s = 0.2) { return hold(512, 512, 0, 512, s); }
  std::string open(double s = 1.2) { return hold(0, 0, 0, 1023, s); }
};

int main() {
  constexpr int M = 512, L = 0, H = 1023;
  { // the opening: held a second, once; and nothing until the sticks have been back
    Radio r;
    CHECK(r.rest().empty());
    CHECK(r.open(0.9).empty());
    CHECK(r.rest().empty());
    CHECK(r.open(3) == "T");
    CHECK(r.hold(L, M, L, M, 1).empty()); // (straight from the corner to the left: no Back)
    CHECK(r.rest().empty());
    CHECK(r.hold(M, H, L, M, 0.3) == "U");
    CHECK(r.rest().empty());
    CHECK(r.hold(M, L, L, M, 1.05) == "DDDD"); // at once, after 0.5 s, then each 0.2 s
    CHECK(r.rest().empty());
    CHECK(r.hold(H, M, L, M, 2) == "S"); // once
    CHECK(r.rest().empty());
    CHECK(r.hold(L, M, L, M, 2) == "B");
    CHECK(r.rest().empty());
    CHECK(r.hold(M + 200, M, L, M, 1).empty()); // not far enough
    CHECK(r.hold(H, H, L, M, 1).empty());       // neither way
    CHECK(r.rest().empty());
    CHECK(r.open() == "T"); // closes it
  }
  { // the throttle up, or yaw out: no step
    Radio r;
    r.rest();
    CHECK(r.hold(M, H, 200, M, 1).empty());
    CHECK(r.rest().empty());
    CHECK(r.hold(H, M, L, H, 1).empty());
    CHECK(r.hold(0, 0, 200, H, 2).empty());
  }
  { // each of Betaflight's stick commands, 2 s: no opening
    const int c[][4] = {{M, M, L, L}, {M, M, L, H}, {M, L, L, L}, {H, H, L, L}, {L, M, L, L}, {M, H, L, L}, {H, M, L, L}, {H, L, L, L},
                        {M, L, H, L}, {M, L, H, H}, {M, H, H, M}, {M, L, H, M}, {H, M, H, M}, {L, M, H, M}, {M, H, M, L}};
    for (const auto &s : c) {
      Radio r;
      r.rest();
      CHECK(r.hold(s[0], s[1], s[2], s[3], 2).empty());
    }
  }
  { // armed by channel 5: the menu closes once, and no step until it is disarmed and the sticks have been back
    Radio r;
    r.rest();
    CHECK(r.open() == "T");
    r.rest();
    r.l.steady_arm = -1; // (three packets that do not agree)
    CHECK(r.hold(M, H, L, M, 0.1).empty());
    r.l.steady_arm = 1;
    CHECK(r.rest(1) == "C");
    CHECK(r.open(3).empty() && r.hold(M, H, L, M, 1).empty());
    r.l.steady_arm = 0;
    CHECK(r.hold(M, H, L, M, 1).empty());
    CHECK(r.rest().empty());
    CHECK(r.hold(M, H, L, M, 0.2) == "U");
  }
  for (const char *m : {"ACRO", "AIR", "ANGL", "!FS!", "HOLD"}) { // armed, as the flight controller says (by its sticks)
    Radio r;
    r.l.mode = m, r.l.mode_at = r.t;
    CHECK(r.rest() == "C");
    CHECK(r.open(3).empty());
    r.silent = true, r.t += 11, r.silent = false, r.l.mode_at = 0; // (that long without a word from it: it is off)
    r.rest();
    CHECK(r.open() == "T");
  }
  for (const char *m : {"ACRO*", "AIR!", "ANGL?", "OK", "WAIT", "!ERR"}) {
    Radio r;
    r.l.mode = m, r.l.mode_at = r.t;
    r.rest();
    CHECK(r.open() == "T");
  }
  { // nothing heard for a while: the opening starts again, no stick held goes on
    Radio r;
    r.rest();
    CHECK(r.open(0.8).empty());
    r.silent = true;
    CHECK(r.open(2).empty());
    r.silent = false;
    CHECK(r.open(0.8).empty());
    CHECK(r.open(0.4) == "T");
    r.rest();
    CHECK(r.hold(M, H, L, M, 0.1) == "U");
    r.silent = true;
    CHECK(r.hold(M, H, L, M, 3).empty());
    CHECK(!r.nav.step(nullptr, r.t));
  }
  { // no stick packet yet, or channel 5 not known
    Radio r;
    r.l.steady_arm = -1;
    CHECK(r.open(3).empty());
    fpv::ElrsLink none;
    none.sticks_at = r.t;
    CHECK(!r.nav.step(&none, r.t));
  }
  return g_fail ? 1 : 0;
}
