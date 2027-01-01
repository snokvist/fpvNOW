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

GameProcess::GameProcess(std::string program, std::function<bool()> there, std::function<void(std::string)> says, double least, bool plain)
    : _thread([this, p = std::move(program), t = std::move(there), y = std::move(says), least, plain] { run(p, t, y, least, plain); }) {}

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

int GameProcess::start(std::string program, bool plain) {
  char size[] = "--resolution", least[] = "1x1", own[] = "--", by[] = "--by-fpvnow"; // (its window stays out of the way: Godot's words, then its own)
  char display[] = "--display-driver", offscreen[] = "offscreen", driver[] = "--rendering-driver", es[] = "opengl3_es", pictures[] = "--plain", sound[] = "--audio-output-latency", ms[] = "30"; // (the first: of the game's own Godot for such a board; the last: of 15 ms its sound ran out now and then, beside ExpressLRS)
  char *const windowed[] = {program.data(), size, least, own, by, nullptr}, *const bare[] = {program.data(), display, offscreen, driver, es, sound, ms, own, by, pictures, nullptr};
  char *const *const argv = plain ? bare : windowed;
  const int in = open("/dev/null", O_RDONLY | O_CLOEXEC);
  sigset_t all, was; // (a SIGTERM before the child has its own handling would only set a flag of this program's, and be lost)
  sigfillset(&all), pthread_sigmask(SIG_SETMASK, &all, &was);
  const pid_t me = getpid(), pid = fork();
  if (pid == 0) { // (only what is safe after a fork of many threads)
    signal(SIGTERM, SIG_DFL), signal(SIGINT, SIG_DFL);
    pthread_sigmask(SIG_SETMASK, &was, nullptr);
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
  pthread_sigmask(SIG_SETMASK, &was, nullptr);
  if (in >= 0)
    close(in);
  return pid;
}

void GameProcess::run(std::string program, const std::function<bool()> &there, const std::function<void(std::string)> &says, double least, bool plain) {
  constexpr double kLook = 0.2, kSlow = 15; // s
  for (double before = plain ? 0 : kOthersS; wait(before) && !there(); before = kOthersS) { // (on such a board nobody else starts one)
    const pid_t pid = start(program, plain);
    if (pid < 0)
      return says("The game could not be started");
    std::fprintf(stderr, "simulator: started %s\n", program.c_str());
    int status = 0;
    bool ended = false;
    double ran = 0;
    while (!ended && wait(kLook)) {
      ended = waitpid(pid, &status, WNOHANG) == pid;
      if (ran < kSlow && (ran += kLook) >= kSlow) // (once it is there, these words are not shown)
        says("The game does not answer: fpvnow.log says more");
    }
    if (ended) {
      const int how = WIFEXITED(status) ? WEXITSTATUS(status) : -WTERMSIG(status);
      std::fprintf(stderr, "simulator: the game has ended (%d)\n", how);
      if (ran < least)
        return says("The game does not start (" + std::to_string(how) + "): fpvnow.log says more");
      says("The game has ended: starting it again");
      continue;
    }
    kill(pid, SIGTERM);
    for (int k = 0; k < 60 && waitpid(pid, &status, WNOHANG) != pid; k++) { // (not for ever: the window waits for this)
      if (k == 40)
        kill(pid, SIGKILL);
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    return;
  }
}

} // namespace fpv
