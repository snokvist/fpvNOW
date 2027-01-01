// SPDX-License-Identifier: GPL-2.0-only
// The simulator installed beside fpvNOW (game/fpvnow-sim), started by itself while Sim is on and ended with it. One that is
// started by hand goes first: this waits a moment for it. One that falls over is started again.
#pragma once
#include <condition_variable>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

namespace fpv {

class GameProcess {
public:
  static std::string installed(); // the program; "": there is none
  // there: a game is connected. says: why there is none, for the menu. Both on another thread, until this ends.
  // least: one that ends within so many seconds does not work, and is not started again. plain: on a board with no desktop, and its picture as it is
  GameProcess(std::string program, std::function<bool()> there, std::function<void(std::string)> says, double least = 5, bool plain = false);
  ~GameProcess(); // ends the one it started, by force after two seconds
  static constexpr double kOthersS = 1.2; // (a running game looks for fpvNOW twice a second)

private:
  void run(std::string program, const std::function<bool()> &there, const std::function<void(std::string)> &says, double least, bool plain);
  static int start(std::string program, bool plain); // its pid
  bool wait(double s); // false: it is to end
  std::mutex _m;
  std::condition_variable _wake;
  bool _stop = false;
  std::thread _thread; // (it stays as long as the game does: the game's end is tied to it, PR_SET_PDEATHSIG)
};

} // namespace fpv
