// SPDX-License-Identifier: GPL-2.0-only
// The board's clocks (src/board_clocks.h) on files in its place: held, and put back, also by a program that is killed.
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <thread>

#include "../src/board_clocks.h"

namespace fs = std::filesystem;

int main() {
  char name[] = "/tmp/fpvnow-clock-XXXXXX";
  const fs::path dir = mkdtemp(name);
  fs::create_directories(dir / "dmc"), fs::create_directories(dir / "fde60000.gpu"), fs::create_directories(dir / "policy0");
  const auto put = [&](const char *chip, const char *what) { std::ofstream(dir / chip / (chip[0] == 'p' ? "scaling_governor" : "governor")) << what; };
  // (a file keeps the longer word's end, which the kernel's does not: its beginning counts)
  const auto is = [&](const char *chip, const std::string &what) {
    std::ifstream f(dir / chip / (chip[0] == 'p' ? "scaling_governor" : "governor"));
    return std::string(std::istreambuf_iterator<char>(f), {}).rfind(what, 0) == 0;
  };
  int bad = 0;
  const auto want = [&](bool ok, const char *what) {
    std::printf("%s: %s\n", ok ? "ok" : "WRONG", what);
    bad += !ok;
  };
  put("dmc", "dmc_ondemand\n"), put("fde60000.gpu", "simple_ondemand\n"), put("policy0", "interactive\n");
  {
    const fpv::BoardClocks c({fpv::BoardClocks::Graphics, fpv::BoardClocks::Processor}, dir, dir);
    want(is("fde60000.gpu", "performance") && is("policy0", "performance"), "held while it lives");
    want(is("dmc", "dmc_ondemand"), "what was not asked for is left alone");
  }
  want(is("fde60000.gpu", "simple_ondemand") && is("policy0", "interactive"), "put back at its end");
  const pid_t p = fork();
  if (p == 0) {
    const fpv::BoardClocks c({fpv::BoardClocks::Graphics, fpv::BoardClocks::Processor}, dir, dir);
    pause();
    _exit(0);
  }
  const auto soon = [&](const char *what) {
    for (int i = 0; i < 200 && !is("fde60000.gpu", what); i++)
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    return is("fde60000.gpu", what);
  };
  want(soon("performance"), "held by another program");
  kill(p, SIGKILL), waitpid(p, nullptr, 0);
  want(soon("simple_ondemand") && (usleep(50000), is("policy0", "interactive")), "put back when that is killed");
  const fpv::BoardClocks none({fpv::BoardClocks::Graphics}, dir / "nothing", dir / "nothing");
  fs::remove_all(dir);
  return bad != 0;
}
