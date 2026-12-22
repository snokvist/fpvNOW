// SPDX-License-Identifier: GPL-2.0-only
// The MediaTek card's SDR mode, brought up from the menu (optional): a compatible card (MT7922 or MT7921) still in Wi-Fi
// mode is switched by mt-wifi-sdr's own tools/sdr-up.sh (Bluetooth off, the stock driver out, its SDR build in), run
// directly as root, else by sudo -n (passwordless sudo; never a prompt). The script is looked for in $FPVNOW_MT_SDR,
// ~/mt-wifi-sdr, and under sudo the invoking user's ~/mt-wifi-sdr. tools/sdr-down.sh switches back.
#pragma once
#include <atomic>
#include <mutex>
#include <string>
#include <thread>

namespace fpv {

// A compatible card the driver has (in Wi-Fi mode where wsdr::mt_card_pid() finds none in SDR mode): "MT7922" or
// "MT7921"; "" none
std::string mt_card();

class MtBringup {
public:
  ~MtBringup();
  std::string script() const; // the sdr-up.sh found ("" none)
  void start();               // (one at a time) on a thread of its own
  enum class State { Idle, Running, Done, Failed };
  State state() const { return _state; }
  std::string message() const; // the script's last line of output, or why it did not run
private:
  std::atomic<State> _state{State::Idle};
  mutable std::mutex _m;
  std::string _message;
  std::thread _t;
};

} // namespace fpv
