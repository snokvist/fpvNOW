// SPDX-License-Identifier: GPL-2.0-only
#include "game_process.h"

#include <fcntl.h>
#include <sched.h>
#include <signal.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <utility>

namespace fpv {

std::string GameProcess::installed() {
  std::error_code ec;
  const std::string p = (std::filesystem::read_symlink("/proc/self/exe", ec).parent_path() / "game" / "fpvnow-sim").string();
  return access(p.c_str(), X_OK) == 0 ? p : "";
}

GameProcess::GameProcess(std::string program, std::function<bool()> there)
    : _thread([this, p = std::move(program), t = std::move(there)] { run(p, t); }) {}

GameProcess::~GameProcess() {
  {
    const std::lock_guard l(_m);
    _stop = true;
  }
  _wake.notify_all();
  _thread.join();
}

bool GameProcess::wait(double s) {
  std::unique_lock l(_m);
  return !_wake.wait_for(l, std::chrono::duration<double>(s), [this] { return _stop; });
}

void GameProcess::run(std::string program, const std::function<bool()> &there) {
  if (!wait(kOthersS) || there())
    return;
  char size[] = "--resolution", least[] = "1x1", own[] = "--", by[] = "--by-fpvnow"; // (its window stays out of the way: Godot's words, then its own)
  char *const argv[] = {program.data(), size, least, own, by, nullptr};
  const int in = open("/dev/null", O_RDONLY | O_CLOEXEC);
  const pid_t me = getpid(), pid = fork();
  if (pid == 0) { // (only what is safe after a fork of many threads)
    signal(SIGTERM, SIG_DFL), signal(SIGINT, SIG_DFL);
    prctl(PR_SET_PDEATHSIG, SIGTERM); // (fpvNOW gone, however: the game too)
    if (getppid() != me)
      _exit(127);
    const sched_param normal{};
    sched_setscheduler(0, SCHED_OTHER, &normal);
    setpriority(PRIO_PROCESS, 0, 0);
    dup2(in, 0), dup2(2, 1); // (its messages into fpvNOW's log)
    close_range(3, ~0U, CLOSE_RANGE_CLOEXEC);
    execv(argv[0], argv);
    _exit(127);
  }
  if (in >= 0)
    close(in);
  if (pid < 0)
    return;
  std::fprintf(stderr, "simulator: started %s\n", program.c_str());
  int status = 0;
  while (wait(0.2))
    if (waitpid(pid, &status, WNOHANG) == pid) { // (closed, or fallen over: not started again until Sim is picked again)
      std::fprintf(stderr, "simulator: the game has ended (%d)\n", WIFEXITED(status) ? WEXITSTATUS(status) : -WTERMSIG(status));
      return;
    }
  kill(pid, SIGTERM);
  for (int k = 0; k < 40; k++) {
    if (waitpid(pid, &status, WNOHANG) == pid)
      return;
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  kill(pid, SIGKILL), waitpid(pid, &status, 0);
}

} // namespace fpv
