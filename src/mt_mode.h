// SPDX-License-Identifier: GPL-2.0-only
// The MediaTek card (MT7922 or MT7921) between Wi-Fi and SDR mode, switched from here: mt-wifi-sdr's own
// tools/sdr-up.sh (Bluetooth off, the stock driver out, its SDR driver in) and tools/sdr-down.sh (back), from the
// submodule external/mt-wifi-sdr, whose driver is built there for the running kernel (its tools/build.sh). Run
// directly as root, else by sudo -n (passwordless sudo; never a prompt), on a thread of its own, in a session of its
// own (a Ctrl+C for fpvNOW does not stop a script half way: fpvNOW waits for it, then switches back).
#pragma once
#include <atomic>
#include <mutex>
#include <string>
#include <thread>

namespace fpv {

// A compatible card the stock or the SDR driver has: "MT7922" or "MT7921"; "" none (the ids as wifi-sdr's mt_chip.h has
// them; its mt_card_pid() sees cards in SDR mode only)
std::string mt_card();
// mt-wifi-sdr's SDR module is loaded (its "sdr" parameter: the stock module has none), whole or half way
bool mt_sdr_module();

class MtMode {
public:
  ~MtMode() { wait(); }
  void start(bool sdr); // to SDR mode, or back to Wi-Fi (one at a time)
  void wait();
  enum class State { Idle, Running, Done, Failed };
  State state() const { return _state; }
  bool to_sdr() const { return _sdr; } // what the last start() was for
  std::string message() const;         // the script's last line of output, or why it did not run
private:
  std::atomic<State> _state{State::Idle};
  std::atomic<bool> _sdr{false};
  mutable std::mutex _m;
  std::string _message;
  std::thread _t;
};

} // namespace fpv
