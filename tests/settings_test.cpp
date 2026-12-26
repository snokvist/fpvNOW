// SPDX-License-Identifier: GPL-2.0-only
// The settings file (src/settings.h): kept whole where a write fails, as on a full disk.
#include <sys/resource.h>

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <filesystem>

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
  s.hud = false, s.hud_moves = false;
  s.channel_mhz = 5806, s.camera_id = 0x5742, s.stick_link = 77;
  s.save();
  CHECK(fpv::Settings::load().channel_mhz == 5806);
  CHECK(!fpv::Settings::load().hud && !fpv::Settings::load().hud_moves);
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
