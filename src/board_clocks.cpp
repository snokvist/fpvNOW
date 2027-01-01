// SPDX-License-Identifier: GPL-2.0-only
#include "board_clocks.h"

#include <fcntl.h>
#include <signal.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string_view>
#include <vector>

namespace fpv {

BoardClocks::BoardClocks(const std::vector<Part> &parts, const std::string &devices, const std::string &processor) {
  struct Clock {
    int fd;
    std::string was, name;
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
        clocks.push_back({fd, was, name});
    }
  };
  for (const Part p : parts) // (as Rockchip names them)
    p == Processor ? look(processor, "policy") : look(devices, p == Graphics ? "gpu" : p == Memory ? "dmc" : "rkvdec");
  int ends[2];
  if (!clocks.empty() && pipe2(ends, O_CLOEXEC) == 0) {
    sigset_t every, before; // (the keeper begins deaf: what ends fpvNOW is often sent to both)
    sigfillset(&every), pthread_sigmask(SIG_SETMASK, &every, &before);
    _keeper = fork();
    if (_keeper == 0) { // (only what is safe after a fork of many threads)
      prctl(PR_SET_NAME, "fpvnow-clocks");
      dup2(ends[0], 0); // (the rest of what fpvNOW has open is closed: nobody waits for an end that this one holds)
      int next = 1;
      for (Clock &c : clocks) // (each fd is higher than the place it goes to, or there already: they were opened after 0, 1 and 2)
        dup2(c.fd, next), c.fd = next++;
      close_range(static_cast<unsigned>(next), ~0U, 0);
      char c;
      while (read(0, &c, 1) < 0 && errno == EINTR) {
      }
      bool ok = true;
      for (const Clock &k : clocks)
        ok &= pwrite(k.fd, k.was.data(), k.was.size(), 0) > 0;
      _exit(!ok);
    }
    pthread_sigmask(SIG_SETMASK, &before, nullptr);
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
