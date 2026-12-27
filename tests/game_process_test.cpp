// SPDX-License-Identifier: GPL-2.0-only
// The simulator started with Sim and ended with it (src/game_process.h), with a script in its place.
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <thread>

#include "../src/game_process.h"

static int g_fail = 0;
#define CHECK(c) ((c) ? void() : void((g_fail++, std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c))))

int main() {
  namespace fs = std::filesystem;
  using Clock = std::chrono::steady_clock;
  const fs::path dir = fs::temp_directory_path() / ("fpvnow-game-test-" + std::to_string(getpid()));
  fs::create_directories(dir);
  const std::string script = dir / "game", says = dir / "says";
  const auto make = [&](const std::string &body) {
    fs::remove(says);
    std::ofstream(script) << "#!/bin/sh\necho \"$4 $$\" > " << says << ".new; mv " << says << ".new " << says << "\n" << body << "\n";
    chmod(script.c_str(), 0755);
  };
  const auto sleep = [](double s) { std::this_thread::sleep_for(std::chrono::duration<double>(s)); };
  const auto pid = [&] { // once it runs; 0: it does not
    std::string arg;
    pid_t p = 0;
    for (int k = 0; k < 100 && !p; k++)
      sleep(0.05), std::ifstream(says) >> arg >> p;
    CHECK(!p || arg == "--by-fpvnow");
    return p;
  };
  const auto runs = [](pid_t p) { return kill(p, 0) == 0; };
  const auto took = [](const auto &f) {
    const auto t = Clock::now();
    f();
    return std::chrono::duration<double>(Clock::now() - t).count();
  };
  std::optional<fpv::GameProcess> g;

  make("exec sleep 60");
  g.emplace(script, [] { return false; });
  pid_t p = pid();
  CHECK(p && runs(p));
  CHECK(took([&] { g.reset(); }) < 1.5 && !runs(p)); // (gone with it, and reaped)

  make("trap '' TERM; while :; do sleep 0.1; done"); // one that does not want to
  g.emplace(script, [] { return false; });
  p = pid();
  CHECK(p && runs(p));
  CHECK(took([&] { g.reset(); }) < 4 && !runs(p));

  make("exit 3"); // one that ends by itself: once
  g.emplace(script, [] { return false; });
  CHECK(pid());
  fs::remove(says), sleep(2);
  CHECK(!fs::exists(says));
  g.reset();

  make("exec sleep 60"); // another one is there already; Sim is left at once; there is none
  g.emplace(script, [] { return true; });
  sleep(fpv::GameProcess::kOthersS + 0.5), g.reset();
  g.emplace(script, [] { return false; });
  CHECK(took([&] { g.reset(); }) < 0.5);
  CHECK(!fs::exists(says));
  g.emplace((dir / "none").string(), [] { return false; });
  sleep(fpv::GameProcess::kOthersS + 0.5), g.reset();
  CHECK(fpv::GameProcess::installed().empty());

  // fpvNOW killed: the game does not stay
  make("exec sleep 60");
  const pid_t us = fork();
  if (us == 0) {
    fpv::GameProcess of_ours(script, [] { return false; });
    sleep(60);
    _exit(0);
  }
  p = pid();
  CHECK(p && runs(p));
  kill(us, SIGKILL), waitpid(us, nullptr, 0);
  for (int k = 0; k < 40 && runs(p); k++)
    sleep(0.05);
  CHECK(!runs(p));
  fs::remove_all(dir);
  std::printf(g_fail ? "%d failed\n" : "ok\n", g_fail);
  return g_fail != 0;
}
