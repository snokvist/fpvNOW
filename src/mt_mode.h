// SPDX-License-Identifier: GPL-2.0-only
// The MediaTek card (MT7922 or MT7921) between Wi-Fi and SDR mode, switched from here: waybeam-sdr's own
// tools/sdr-up.sh (Bluetooth off, the stock driver out, its SDR driver in) and tools/sdr-down.sh (back), from the
// folder external/waybeam-sdr/mediatek, whose driver is built there for the running kernel (its tools/build.sh). Run
// directly as root, else by sudo -n, on a thread of its own (card.h, run_script; a Ctrl+C: fpvNOW waits
// for the script, then switches back).
#pragma once
#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "card.h"

namespace fpv {

// A compatible card the stock or the SDR driver has: "MT7922" or "MT7921"; "" none (the ids as waybeam-sdr's mt_chip.h has
// them; its mt_card_pid() sees cards in SDR mode only)
std::string mt_card(std::string *at = nullptr, bool anywhere = false); // (at: its PCI address; anywhere: also with another driver, or with none just now)
// waybeam-sdr's SDR module is loaded (its "sdr" parameter: the stock module has none), whole or half way
bool mt_sdr_module();

class MtMode {
public:
  MtMode() = default;
  MtMode(std::string dir, std::string lacks) : _dir(std::move(dir)), _lacks(std::move(lacks)) {} // another card's two scripts: their folder beside fpvnow; what to say where they are not
  ~MtMode() { wait(); }
  void start(bool sdr); // to SDR mode, or back to Wi-Fi (one at a time)
  void wait();
  enum class State { Idle, Running, Done, Failed };
  State state() const { return _state; }
  bool to_sdr() const { return _sdr; } // what the last start() was for
  std::string message() const;         // the script's last line of output, or why it did not run
private:
  const std::string _dir, _lacks;
  std::atomic<State> _state{State::Idle};
  std::atomic<bool> _sdr{false};
  mutable std::mutex _m;
  std::string _message;
  std::thread _t;
};

// The card in SDR mode while a viewer has a job for it, else back in Wi-Fi mode, at the latest at its end; but one that
// something else put in SDR mode is left so. The digital link takes it from Wi-Fi mode, by vfio-pci: mt_link.sh runs now_link on it
class MtCard : public Card {
public:
  MtCard(const std::string &name, std::string at); // (mt_card())
  ~MtCard() override;
  bool on() const override;
  std::unique_ptr<Adapter> open(int slot, double gain_db, const kp::PictureOpts &opts, Picture &pic) override;
  void want(bool sdr) override;
  bool settle() override;
  std::string words() const override;
  std::string link_adapter() const override { return _can_carry ? "pci:" + _at : ""; }
  bool link(const std::vector<std::string> &args) override;
  bool can_link() const override;
  bool linking() const override { return _linking; }
  std::string idle_words() const override { return _ours ? "In SDR mode, not used here" : "In SDR mode, by another program; not used here"; }

private:
  bool over(); // a switch under way has ended, just now
  MtMode _mode;
  bool _ours = false, _switching = false; // (ours: its SDR module is in, whole or half way, by a switch here)
  bool _away = false; // from the start: another program has it, or an fpvNOW that crashed a moment ago and it comes back
  double _from = 0; // (when that was)
  // The link's
  const std::string _at;
  bool _can_carry; // there is an IOMMU, and what it needs is beside fpvnow
  int _fd;         // locked while now_link is to run
  std::atomic<bool> _linking{false}, _stopping{false}; // it runs, or the card is not back yet; it was asked to end
  std::string _said; // why it ended by itself, or cannot start (its thread's while _linking, else the window's)
  std::thread _run;
};

} // namespace fpv
