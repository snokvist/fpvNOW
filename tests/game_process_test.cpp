// SPDX-License-Identifier: GPL-2.0-only
// The simulator started with Sim and ended with it (src/game_process.h), with a script in its place.
#include <signal.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "../src/game_process.h"

static int g_fail = 0;
#define CHECK(c) ((c) ? void() : void((g_fail++, std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c))))

int main() {
  namespace fs = std::filesystem;
  using Clock = std::chrono::steady_clock;
  const fs::path dir = fs::temp_directory_path() / ("fpvnow-game-test-" + std::to_string(getpid()));
  fs::create_directories(dir);
  const std::string script = dir / "game", says_file = dir / "says";
  const auto make = [&](const std::string &body) {
    fs::remove(says_file);
    std::ofstream(script) << "#!/bin/sh\necho \"$4 $$\" > " << says_file << ".new; mv " << says_file << ".new " << says_file << "\n" << body << "\n";
    chmod(script.c_str(), 0755);
  };
  const auto sleep = [](double s) { std::this_thread::sleep_for(std::chrono::duration<double>(s)); };
  const auto pid = [&] { // once it runs; 0: it does not
    std::string arg;
    pid_t p = 0;
    for (int k = 0; k < 100 && !p; k++)
      sleep(0.05), std::ifstream(says_file) >> arg >> p;
    CHECK(!p || arg == "--by-fpvnow");
    return p;
  };
  const auto runs = [](pid_t p) { // (one that has ended and that nobody has asked about yet, as in a container: it does not)
    std::string stat;
    std::getline(std::ifstream("/proc/" + std::to_string(p) + "/stat"), stat);
    return !stat.empty() && stat.find(") Z ") == std::string::npos;
  };
  const auto took = [](const auto &f) {
    const auto t = Clock::now();
    f();
    return std::chrono::duration<double>(Clock::now() - t).count();
  };
  std::optional<fpv::GameProcess> g;
  std::string said; // (read when g is gone)
  const auto says = [&](std::string w) { said = std::move(w); };
  signal(SIGTERM, [](int) {}); // (as fpvNOW has one)

  make("exec sleep 60");
  g.emplace(script, [] { return false; }, says);
  pid_t p = pid();
  CHECK(p && runs(p));
  CHECK(took([&] { g.reset(); }) < 1.5 && !runs(p)); // (gone with it, and reaped)

  make("trap '' TERM; while :; do sleep 0.1; done"); // one that does not want to
  g.emplace(script, [] { return false; }, says);
  p = pid();
  CHECK(p && runs(p));
  CHECK(took([&] { g.reset(); }) < 4 && !runs(p));

  make("exit 3"); // one that ends by itself: once
  g.emplace(script, [] { return false; }, says);
  CHECK(pid());
  fs::remove(says_file), sleep(2);
  CHECK(!fs::exists(says_file));
  g.reset();
  CHECK(said.find("does not start (3)") != std::string::npos);

  make("exec sleep 0.8"); // one that falls over later: again
  g.emplace(script, [] { return false; }, says, 0.5);
  p = pid();
  fs::remove(says_file);
  const pid_t again = pid();
  CHECK(p && again && p != again);
  g.reset();
  CHECK(said.find("again") != std::string::npos);

  make("exec sleep 60"); // left at the very moment it is started, by many at once: none waits for the end by force
  std::vector<char> large(200 << 20, 1); // (fpvNOW's size: its fork takes a while)
  std::atomic<int> slow{0};
  std::vector<std::thread> all;
  for (int k = 0; k < 24; k++)
    all.emplace_back([&, k] {
      std::optional<fpv::GameProcess> x;
      x.emplace(script, [] { return false; }, [](std::string) {});
      sleep(fpv::GameProcess::kOthersS + 0.00025 * k);
      slow += took([&] { x.reset(); }) > 1.5;
    });
  for (std::thread &t : all)
    t.join();
  CHECK(slow == 0 && large[1]);

  make("exec sleep 60"); // another one is there already; Sim is left at once; there is none
  g.emplace(script, [] { return true; }, says);
  sleep(fpv::GameProcess::kOthersS + 0.5), g.reset();
  g.emplace(script, [] { return false; }, says);
  CHECK(took([&] { g.reset(); }) < 0.5);
  CHECK(!fs::exists(says_file));
  g.emplace((dir / "none").string(), [] { return false; }, says);
  sleep(fpv::GameProcess::kOthersS + 0.5), g.reset();
  CHECK(said.find("does not start (127)") != std::string::npos);

  // fpvNOW killed: the game does not stay
  make("exec sleep 60");
  const pid_t us = fork();
  if (us == 0) {
    fpv::GameProcess of_ours(script, [] { return false; }, says);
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
