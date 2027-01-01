// SPDX-License-Identifier: GPL-2.0-only
#include "../src/screen_mode.h"

#include <cstdio>

static int failed = 0;
#define CHECK(x) ((x) ? void() : void((failed++, std::printf("%s:%d: %s\n", __FILE__, __LINE__, #x))))
using fpv::ScreenMode;

int main() {
  std::vector<ScreenMode> screen = {{1280, 720, 60}, {1920, 1080, 60}, {1920, 1080, 59.94}, {1920, 1080, 143.98}, {1920, 1080, 74.97}, {1920, 1080, 50}, {1920, 1080, 24}, {1280, 720, 50}, {720, 576, 50}, {1920, 1080, 99.93}, {640, 480, 72.8}};
  ScreenMode on{1920, 1080, 143.98}, saved;
  bool refuse = false;
  int sets = 0, saves = 0;
  const auto set = [&](const ScreenMode &m) {
    if (refuse && m.w > 0)
      return false;
    return sets++, on = m.w ? m : ScreenMode{1920, 1080, 143.98}, true;
  };
  const auto modes = [&] {
    std::vector<ScreenMode> v = screen;
    for (ScreenMode &m : v)
      m.now = m.same(on);
    return v;
  };
  bool board = false;
  fpv::ScreenModes s({}, [&] { return board ? modes() : std::vector<ScreenMode>{}; }, set, [&](const ScreenMode &m) { saved = m, saves++; });
  s.begin();
  CHECK(sets == 0 && !s.any()); // (a PC: the system's)
  board = true, s.begin();
  CHECK(s.any());
  std::string all;
  for (const ScreenMode &m : s.list())
    all += m.name() + "; ";
  CHECK(all == "Auto; 1920x1080, 144 Hz; 1920x1080, 100 Hz; 1920x1080, 60 Hz; 1920x1080, 50 Hz; 1280x720, 60 Hz; 1280x720, 50 Hz; 720x576, 50 Hz; 640x480, 73 Hz; ");
  CHECK(s.at() == 0 && s.words(0).rfind("Now 1920x1080, 144 Hz", 0) == 0);

  s.pick(0, 100); // (it is that one)
  CHECK(sets == 0 && !s.trial());
  s.pick(2, 100); // not kept
  CHECK(on.same({1920, 1080, 100}) && s.trial() && s.at() == 2 && s.left(100) == 15 && !s.tick(114.9) && saves == 0);
  CHECK(s.tick(115) && on.same({1920, 1080, 144}) && s.at() == 0 && !s.trial() && !s.tick(200) && saves == 0 && s.words(200).rfind("Now 1920x1080, 144 Hz", 0) == 0);
  s.pick(2, 200), s.keep(); // kept
  CHECK(saves == 1 && saved.same({1920, 1080, 100}) && !s.tick(300) && on.same({1920, 1080, 100}) && s.at() == 2);
  s.pick(5, 300), s.pick(6, 310); // another on top of it: a trial of its own, and back to the one kept
  CHECK(on.same({1280, 720, 50}) && !s.tick(324) && s.tick(325) && on.same({1920, 1080, 100}) && saves == 1);
  refuse = true;
  s.pick(5, 400);
  CHECK(!s.trial() && s.at() == 2 && s.words(400) == "1280x720, 60 Hz did not work");
  { // another screen than the one it was chosen for
    fpv::ScreenModes other({1280, 720, 60}, modes, set, [](const ScreenMode &) {});
    other.begin();
    CHECK(other.at() == 0 && on.same({1920, 1080, 144}));
    refuse = false, other.again(); // the one it was chosen for comes later
    CHECK(on.same({1280, 720, 60}) && other.at() == 5 && !other.trial());
    other.pick(6, 500), other.again(); // (one on trial stays on trial)
    CHECK(other.trial() && other.tick(515) && on.same({1280, 720, 60}));
  }
  { // many: no longer than fits, and the one that is on is there
    std::vector<ScreenMode> many;
    for (int k = 0; k < 40; k++)
      many.push_back({640 + 16 * k, 480, 60});
    many[3].now = true;
    const auto l = fpv::ScreenModes::offered(many, many[3]);
    CHECK(l.size() == fpv::ScreenModes::kMost && l.back().same(many[3]));
  }
  return failed != 0;
}
