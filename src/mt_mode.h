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

#include "card.h"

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

// The card in SDR mode while a viewer has a job for it, else back in Wi-Fi mode, at the latest at its end; but one that
// something else put in SDR mode is left so
class MtCard : public Card {
public:
  explicit MtCard(std::string name) : _name(std::move(name)) {} // (mt_card())
  ~MtCard() override;
  std::string name() const override { return _name; }
  std::string tag() const override { return "MT"; }
  bool elrs() const override { return true; }
  bool on() const override;
  std::unique_ptr<Adapter> open(int slot, double gain_db, const kp::PictureOpts &opts, Picture &pic) override;
  void want(bool sdr) override;
  bool settle() override;
  std::string words() const override;
  std::string idle_words() const override { return _ours ? "In SDR mode, not used here" : "In SDR mode, by another program; not used here"; }

private:
  bool over(); // a switch under way has ended, just now
  const std::string _name;
  MtMode _mode;
  bool _ours = false, _switching = false; // (ours: its SDR module is in, whole or half way, by a switch here)
};

} // namespace fpv
