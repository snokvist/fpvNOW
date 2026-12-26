// SPDX-License-Identifier: GPL-2.0-only
// A radio's sticks through the menu (src/stick_nav.h): the steps, and what must give none.
#include <cstdio>
#include <string>

#include "../src/stick_nav.h"

static int g_fail = 0;
#define CHECK(c)                                                 \
  do {                                                           \
    if (!(c)) {                                                  \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);   \
      g_fail++;                                                  \
    }                                                            \
  } while (0)

constexpr int M = 512, L = 0, H = 1023;

struct Radio {
  fpv::StickNav nav;
  fpv::ElrsLink l;
  double t = 1000;
  bool silent = false;      // no packet comes in
  bool telemetry = true;    // ... none from its receiver
  explicit Radio(const std::string &mode = "ACRO*") {
    l.steady_arm = 0, l.mode = mode;
    rest();
  }
  // the sticks so for s seconds: the steps it gave
  std::string hold(int roll, int pitch, int throttle, int yaw, double s) {
    std::string got;
    for (const double end = t + s; t < end - 1e-9; t += 0.025) {
      if (!silent) {
        l.steady[0] = roll, l.steady[1] = pitch, l.steady[2] = throttle, l.steady[3] = yaw;
        l.sticks_at = t;
        if (telemetry && !l.mode.empty())
          l.mode_at = t;
      }
      if (const auto n = nav.step(&l, t))
        got += "UDSBOC"[static_cast<int>(*n)];
    }
    return got;
  }
  std::string rest(double s = 0.2) { return hold(M, M, L, M, s); }
  std::string open(double s = 1.2) { return hold(L, L, L, M, s); }
};

int main() {
  { // no word from the quad: the opening held for the 5 s that the throttle has to be low is enough; where it is low already, 1 s
    Radio r("");
    r.rest(8), r.hold(M, M, H, M, 1);
    CHECK(r.open(4.9).empty() && r.open(0.3) == "O" && r.rest().empty() && r.open(0.9).empty() && r.open(0.3) == "O");
  }
  { // the seconds left, where only they are missing: not with the throttle up, armed, or where the quad says how it is
    Radio r("");
    r.hold(M, M, H, M, 1);
    CHECK(r.nav.wait() == 0 && r.rest(0.5).empty() && r.nav.wait() == 5 && r.rest(3).empty() && r.nav.wait() == 2 && r.rest(2).empty() && r.nav.wait() == 0);
    r.l.steady_arm = 1, r.rest(1);
    CHECK(r.nav.wait() == 0);
    Radio s;
    s.hold(M, M, H, M, 1), s.telemetry = false, s.rest(0.5);
    CHECK(s.nav.wait() == 0);
    s.l.steady_arm = 1, s.rest(0.5), s.l.steady_arm = 0, s.rest(0.5); // (disarmed: its word comes soon)
    CHECK(s.nav.wait() == 0 && s.rest(5).empty());
    s.hold(M, M, H, M, 1), s.rest(1.5);
    CHECK(s.nav.wait() == 4); // (its telemetry is long gone)
  }
  { // not asked for a while (the window stood still): what it knew counts no more
    Radio r("");
    CHECK(r.hold(M, M, L, M, 6).empty() && r.hold(H, M, L, M, 0.3) == "S" && r.rest().empty());
    r.t += 2;
    CHECK(r.rest(1).empty() && r.hold(H, M, L, M, 3).empty() && r.rest(2).empty() && r.hold(H, M, L, M, 0.3) == "S");
    r.rest(), r.t -= 100; // (the clock was set back)
    CHECK(r.rest(1).empty() && r.hold(H, M, L, M, 3).empty());
  }
  { // set back in the middle of the opening, and no packet after: the last one is no new one
    Radio r;
    CHECK(r.rest(1).empty() && r.open(0.8).empty());
    r.t -= 100, r.silent = true;
    CHECK(r.rest(3).empty());
  }
  { // ... but not that it flies (armed by its sticks, then nothing more from it), nor that it was not armed: arming closes the menu
    Radio r("ACRO");
    r.telemetry = true, r.rest(1), r.l.mode.clear(), r.t += 2;
    CHECK(r.rest(8).empty() && r.hold(H, M, L, M, 1).empty());
    Radio s;
    s.rest(1), s.t += 2, s.l.steady_arm = 1;
    CHECK(s.rest(0.1) == "C");
  }
  { // the opening, held a second, once; then the steps, each from the middle
    Radio r;
    CHECK(r.open(0.9).empty() && r.rest().empty());
    CHECK(r.open(3) == "O");
    CHECK(r.hold(L, M, L, M, 1).empty()); // (straight from there to the left: no Back)
    CHECK(r.rest().empty() && r.hold(M, H, L, M, 0.3) == "U");
    CHECK(r.rest().empty() && r.hold(M, L, L, M, 1.05) == "DDDD"); // at once, after 0.5 s, then each 0.2 s
    CHECK(r.rest().empty() && r.hold(H, M, L, M, 2) == "S");       // once
    CHECK(r.rest().empty() && r.hold(L, M, L, M, 2) == "B");
    CHECK(r.rest().empty() && r.hold(M + 200, M, L, M, 1).empty()); // not far enough
    CHECK(r.hold(H, H, L, M, 1).empty());                           // neither way
  }
  { // a stick that does not get all the way into its corner (a real one: 76, 75)
    Radio r;
    CHECK(r.hold(100, 100, 12, M, 1.2) == "O");
  }
  { // the throttle up, or yaw out: nothing
    Radio r;
    CHECK(r.hold(M, H, 200, M, 1).empty() && r.rest().empty());
    CHECK(r.hold(H, M, L, H, 1).empty() && r.rest().empty());
    CHECK(r.hold(L, L, 200, M, 2).empty() && r.hold(L, L, L, H, 2).empty() && r.hold(L, L, L, L, 2).empty());
  }
  { // Betaflight's and INAV's stick commands, 2 s each, also with the sticks not quite at their ends: none opens it
    const int c[][4] = {{M, M, L, L}, {M, M, L, H}, {M, L, L, L}, {H, H, L, L}, {L, M, L, L}, {M, H, L, L}, {H, M, L, L}, {H, L, L, L}, {M, L, H, L}, {M, L, H, H},
                        {M, H, H, M}, {M, L, H, M}, {H, M, H, M}, {L, M, H, M}, {M, H, M, L}, {180, 180, L, H}, {180, 180, L, L}, {L, L, L, L}, {H, L, L, H}, {L, H, L, L}};
    for (const auto &s : c) {
      Radio r;
      CHECK(r.hold(s[0], s[1], s[2], s[3], 2).empty());
    }
  }
  { // armed by channel 5: the menu closes, once; nothing until it is off and the sticks have been back
    Radio r;
    CHECK(r.open() == "O" && r.rest().empty());
    r.l.steady_arm = -1; // (three packets that do not agree)
    CHECK(r.hold(M, H, L, M, 0.1).empty());
    r.l.steady_arm = 1, r.l.mode = "ACRO";
    CHECK(r.rest(1) == "C");
    CHECK(r.open(3).empty() && r.hold(M, H, L, M, 1).empty());
    r.l.steady_arm = 0, r.l.mode = "ACRO*";
    CHECK(r.hold(M, H, L, M, 1).empty() && r.rest().empty() && r.hold(M, H, L, M, 0.2) == "U");
    // ... and with nothing more from the flight controller (its battery is out): once the throttle has been low for 5 s
    r.l.steady_arm = 1, r.l.mode = "ACRO";
    CHECK(r.rest() == "C");
    r.telemetry = false, r.l.steady_arm = 0;
    CHECK(r.open(3).empty() && r.rest(3).empty() && r.open() == "O");
  }
  for (const char *m : {"ACRO", "!FS!"}) { // armed by its sticks, which only the flight controller says: also long after its last word
    Radio r;
    r.l.mode = m;
    CHECK(r.rest() == "C" && r.open(3).empty());
    r.telemetry = false;
    CHECK(r.rest(60).empty() && r.open(3).empty());
    r.l.mode.clear(); // (what the link says is cleared: another packet rate)
    CHECK(r.rest(10).empty() && r.open(3).empty());
    Radio already(m); // (the first time it is looked at: nothing has just been armed)
    CHECK(already.rest().empty() && already.open(3).empty());
  }
  for (const char *m : {"AIR!", "ANGL?", "OK", "WAIT", "!ERR"}) {
    Radio r(m);
    CHECK(r.open() == "O");
  }
  { // a flight controller that says nothing: only once the throttle has been low for 5 s, each time
    Radio r("");
    CHECK(r.open(4).empty() && r.rest(1).empty() && r.open() == "O");
    CHECK(r.rest().empty() && r.hold(M, M, 300, M, 0.1).empty() && r.rest().empty());
    CHECK(r.hold(H, M, L, M, 2).empty() && r.rest(3).empty() && r.hold(H, M, L, M, 1) == "S");
  }
  { // its "disarmed" from before the throttle was up counts no more: it may fly, and its telemetry be lost
    Radio r;
    r.rest();
    r.telemetry = false;
    CHECK(r.hold(M, M, 600, M, 3).empty() && r.open(4).empty() && r.rest(1).empty() && r.open() == "O");
  }
  for (const int other : {110, 160, 200}) { // INAV: roll low with pitch in its middle changes the mission
    Radio r;
    CHECK(r.hold(L, other, L, M, 2).empty() && r.rest().empty() && r.hold(other, L, L, M, 2).find('O') == std::string::npos);
  }
  { // nothing heard for a while: the opening starts again, no stick held goes on
    Radio r;
    CHECK(r.open(0.8).empty());
    r.silent = true;
    CHECK(r.open(2).empty());
    r.silent = false;
    CHECK(r.open(0.8).empty() && r.open(0.4) == "O");
    r.rest();
    CHECK(r.hold(M, H, L, M, 0.1) == "U");
    r.silent = true;
    CHECK(r.hold(M, H, L, M, 3).empty());
    CHECK(!r.nav.step(nullptr, r.t));
  }
  { // its receiver away and back: from the start, and armed meanwhile: the menu goes
    Radio r;
    r.rest(1), r.nav.step(nullptr, r.t), r.l.steady_arm = 1;
    CHECK(r.rest(0.1) == "C");
    Radio s("");
    CHECK(s.rest(6).empty() && !s.nav.step(nullptr, s.t) && s.hold(M, M, L, M, 0.3).empty() && s.nav.wait() == 5 && s.hold(H, M, L, M, 1).empty());
  }
  { // the clock set back after the quad's last word (its telemetry is gone): that was not said since the throttle is low
    Radio r;
    r.rest(1), r.telemetry = false, r.hold(M, M, H, M, 1);
    r.t -= 30;
    CHECK(r.open(4.9).empty() && r.open(0.4) == "O");
  }
  return g_fail ? 1 : 0;
}
