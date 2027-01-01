// SPDX-License-Identifier: GPL-2.0-only
#include "gpu_clock.h"

#include <fcntl.h>
#include <signal.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <filesystem>
#include <fstream>

namespace fpv {

GpuClock::GpuClock(const std::string &all) {
  std::error_code ec;
  std::string file, was;
  for (const auto &d : std::filesystem::directory_iterator(all, ec))
    if (d.path().filename().string().find("gpu") != std::string::npos)
      file = (d.path() / "governor").string();
  if (file.empty() || !(std::ifstream(file) >> was) || was == "performance")
    return;
  const int to = open(file.c_str(), O_WRONLY | O_CLOEXEC);
  int ends[2];
  if (to < 0 || pipe2(ends, O_CLOEXEC) != 0) {
    if (to >= 0)
      close(to);
    return;
  }
  sigset_t every, before; // (the keeper begins deaf: what ends fpvNOW is often sent to both)
  sigfillset(&every), pthread_sigmask(SIG_SETMASK, &every, &before);
  _keeper = fork();
  if (_keeper == 0) { // (only what is safe after a fork of many threads)
    prctl(PR_SET_NAME, "fpvnow-clock");
    dup2(ends[0], 0), dup2(to, 1);
    close_range(2, ~0U, 0);
    char c;
    while (read(0, &c, 1) < 0 && errno == EINTR) {
    }
    _exit(pwrite(1, was.data(), was.size(), 0) < 0);
  }
  pthread_sigmask(SIG_SETMASK, &before, nullptr);
  close(ends[0]), _alive = ends[1];
  if (_keeper > 0 && pwrite(to, "performance", 11, 0) == 11)
    std::fprintf(stderr, "the graphics chip's clock: held at its highest (it was: %s)\n", was.c_str());
  else
    std::fprintf(stderr, "the graphics chip's clock stays as it is (%s)\n", was.c_str());
  close(to);
}

GpuClock::~GpuClock() {
  if (_alive >= 0)
    close(_alive);
  if (_keeper > 0)
    waitpid(_keeper, nullptr, 0);
}

} // namespace fpv
