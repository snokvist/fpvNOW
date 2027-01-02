// SPDX-License-Identifier: GPL-2.0-only
// The settings file (src/settings.h): kept whole where a write fails, as on a full disk.
#include <sys/resource.h>

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

#include "../src/settings.h"

static int g_fail = 0;
#define CHECK(c)                                                 \
  do {                                                           \
    if (!(c)) {                                                  \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);   \
      g_fail++;                                                  \
    }                                                            \
  } while (0)

int main() {
  char dir[] = "/tmp/fpvnow-settings-XXXXXX";
  if (!mkdtemp(dir))
    return 1;
  setenv("XDG_CONFIG_HOME", dir, 1);
  fpv::Settings s;
  CHECK(s.hud && s.hud_moves); // (the HUD, until the characters are chosen)
  CHECK(!s.rec_on_arm); // (nothing is recorded unasked)
  CHECK(!s.race_line && s.race_tilt == 25 && s.race_rate == 670); // (the simulator's own)
  s.hud = false, s.hud_moves = false, s.rec_on_arm = true, s.race_line = true, s.race_tilt = 40, s.race_rate = 5000;
  s.channel_mhz = 5806, s.camera_id = 0x5742, s.stick_link = 77;
  s.save();
  CHECK(fpv::Settings::load().channel_mhz == 5806);
  CHECK(!fpv::Settings::load().hud && !fpv::Settings::load().hud_moves && fpv::Settings::load().rec_on_arm);
  CHECK(fpv::Settings::load().race_line && fpv::Settings::load().race_tilt == 40 && fpv::Settings::load().race_rate == 1200); // (what cannot be: the nearest that can)
  // Hide static rows: for how many frames; in a file from when it was a switch, off stays off
  CHECK(fpv::Settings::load().hold_frames == 2);
  const std::string file = std::string(dir) + "/fpvnow/settings.json";
  for (const auto &[text, frames] : {std::pair("{\"hold_torn\": false}", 0), std::pair("{\"hold_torn\": true}", 2), std::pair("{}", 2), std::pair("{\"hold_frames\": 1}", 1), std::pair("{\"hold_frames\": 9}", 2)}) {
    std::ofstream(file) << text;
    CHECK(fpv::Settings::load().hold_frames == frames);
  }
  for (int n : {0, 1, 2}) {
    s.hold_frames = n;
    s.save();
    CHECK(fpv::Settings::load().hold_frames == n);
    std::ifstream f(file); // (a version from before reads the switch)
    const std::string text{std::istreambuf_iterator<char>(f), {}};
    CHECK(text.find(n ? "\"hold_torn\": true" : "\"hold_torn\": false") != std::string::npos);
  }
  // The simulator has its channel, its shape and its sticks to itself: nothing of a real one changes, and it is not on at the next start
  s.digital = true, s.uart = false, s.wide = true, s.save();
  s.set_mode(2);
  CHECK(s.mode() == 2 && !s.digital && s.channel_mhz == 5806 && s.band == 'R' && s.uart && !s.wide && s.stick_link == -1);
  s.watch(5740), s.stick_link = 0, s.save(); // (F1: for once)
  for (fpv::Settings t : {fpv::Settings::load(), (s.set_mode(1), s)}) {
    CHECK(t.mode() == 1 && t.channel_mhz == 5806 && t.stick_link == 77 && !t.uart && t.wide);
    t.set_mode(0);
    CHECK(t.mode() == 0 && t.channel_mhz == 5806);
    t.set_mode(2), t.set_mode(2);
    CHECK(t.mode() == 2 && t.channel_mhz == 5806 && t.band == 'R' && !t.wide && t.uart && t.stick_link == 0);
  }
  // ... and where its radio is heard: over the air, with the link that steers; the real one's adapters keep their jobs
  s.set_mode(0), s.rx2 = fpv::Job::Picture, s.card = fpv::Job::Elrs, s.set_mode(2);
  CHECK(s.uart && s.rx2 != fpv::Job::Elrs && s.card == fpv::Job::Off);
  s.elrs_link = 0x1234, s.set_mode(0), s.elrs_link = 5, s.set_mode(2);
  s.uart = false, s.rx2 = fpv::Job::Elrs, s.stick_link = 0x1234, s.save();
  {
    fpv::Settings t = fpv::Settings::load();
    CHECK(t.card == fpv::Job::Elrs && t.rx2 == fpv::Job::Picture && t.stick_link == 77 && t.elrs_link == 5);
    t.set_mode(2);
    CHECK(!t.uart && t.rx2 == fpv::Job::Elrs && t.card == fpv::Job::Off && t.stick_link == 0x1234 && t.elrs_link == 0x1234);
    t.rx2 = fpv::Job::Picture, t.card = fpv::Job::Elrs, t.stick_link = 0, t.save(); // (0: a receiver on a serial port's)
    t = fpv::Settings::load(), t.set_mode(2);
    CHECK(!t.uart && t.rx2 != fpv::Job::Elrs && t.card == fpv::Job::Elrs && t.stick_link == -1);
  }
  s.set_mode(0), s.save();
  // No file may grow: every write fails, but opening and renaming do not
  std::signal(SIGXFSZ, SIG_IGN);
  rlimit was{}, none{};
  getrlimit(RLIMIT_FSIZE, &was);
  none = {0, was.rlim_max};
  setrlimit(RLIMIT_FSIZE, &none);
  s.channel_mhz = 5658;
  s.save();
  setrlimit(RLIMIT_FSIZE, &was);
  const fpv::Settings kept = fpv::Settings::load();
  CHECK(kept.channel_mhz == 5806 && kept.camera_id == 0x5742 && kept.stick_link == 77);
  CHECK(!std::filesystem::exists(fpv::config_dir() + "/settings.json.tmp"));
  // Room again: saved as ever
  s.save();
  CHECK(fpv::Settings::load().channel_mhz == 5658);
  std::filesystem::remove_all(dir);
  std::printf(g_fail ? "%d failed\n" : "ok\n", g_fail);
  return g_fail ? 1 : 0;
}
