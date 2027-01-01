// SPDX-License-Identifier: GPL-2.0-only
#include "board_clocks.h"

#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string_view>
#include <vector>

namespace fpv {

BoardClocks::BoardClocks(const std::vector<Part> &parts, const std::string &devices, const std::string &processor) {
  struct Clock {
    int fd;
    std::string was, file, name;
  };
  std::vector<Clock> clocks;
  const auto look = [&](const std::string &all, std::string_view part) {
    std::error_code ec;
    for (const auto &d : std::filesystem::directory_iterator(all, ec)) {
      const std::string name = d.path().filename().string(), file = (d.path() / "governor").string(), scaling = (d.path() / "scaling_governor").string();
      if (name.find(part) == std::string::npos)
        continue;
      const std::string &f = access(scaling.c_str(), F_OK) == 0 ? scaling : file;
      std::string was;
      if (!(std::ifstream(f) >> was) || was == "performance")
        continue;
      if (const int fd = open(f.c_str(), O_WRONLY | O_CLOEXEC); fd >= 0)
        clocks.push_back({fd, was, f, name});
    }
  };
  for (const Part p : parts) // (as Rockchip names them)
    p == Processor ? look(processor, "policy") : look(devices, p == Graphics ? "gpu" : p == Memory ? "dmc" : "rkvdec");
  int ends[2];
  if (!clocks.empty() && pipe2(ends, O_CLOEXEC) == 0) {
    // the keeper: a shell, which has nothing of this program's memory. It is deaf, from its beginning on: what ends fpvNOW is often sent to all of its group
    std::vector<std::string> words{"sh", "-c", "trap '' HUP INT QUIT TERM; read x; while [ $# -gt 1 ]; do printf %s \"$1\" > \"$2\"; shift 2; done", "fpvnow-clocks"};
    for (const Clock &c : clocks)
      words.insert(words.end(), {c.was, c.file});
    std::vector<char *> argv;
    for (std::string &w : words)
      argv.push_back(w.data());
    argv.push_back(nullptr);
    sigset_t every;
    sigfillset(&every);
    posix_spawnattr_t how;
    posix_spawnattr_init(&how), posix_spawnattr_setsigmask(&how, &every), posix_spawnattr_setflags(&how, POSIX_SPAWN_SETSIGMASK);
    posix_spawn_file_actions_t files;
    posix_spawn_file_actions_init(&files), posix_spawn_file_actions_adddup2(&files, ends[0], 0);
    if (posix_spawn(&_keeper, "/bin/sh", &files, &how, argv.data(), environ) != 0)
      _keeper = -1;
    posix_spawn_file_actions_destroy(&files), posix_spawnattr_destroy(&how);
    close(ends[0]), _alive = ends[1];
  }
  for (const Clock &c : clocks) {
    const bool held = _keeper > 0 && pwrite(c.fd, "performance", 11, 0) == 11;
    std::fprintf(stderr, "clock of %s: %s (%s)\n", c.name.c_str(), held ? "held at its highest, it was" : "stays as it is", c.was.c_str());
    close(c.fd);
  }
}

BoardClocks::~BoardClocks() {
  if (_alive >= 0)
    close(_alive);
  if (_keeper > 0)
    waitpid(_keeper, nullptr, 0);
}

} // namespace fpv
