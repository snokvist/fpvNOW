// SPDX-License-Identifier: GPL-2.0-only
#include "mt_mode.h"

#include <unistd.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <stdexcept>

#include "decode.h"
#include "mt_chip.h"

namespace fpv {

std::string mt_card() {
  std::error_code ec;
  for (std::filesystem::directory_iterator it("/sys/bus/pci/drivers/mt7921e", ec), end; !ec && it != end; it.increment(ec)) {
    std::string id;
    std::getline(std::ifstream(it->path() / "device"), id);
    if (id == "0x0616" || id == "0x7922")
      return "MT7922";
    if (id == "0x7961" || id == "0x0608")
      return "MT7921";
  }
  return "";
}

bool mt_sdr_module() {
  std::error_code ec;
  return std::filesystem::exists("/sys/module/mt7921_common/parameters/sdr", ec);
}

std::string MtMode::message() const {
  std::lock_guard<std::mutex> l(_m);
  return _message;
}

void MtMode::wait() {
  if (_t.joinable())
    _t.join();
}

void MtMode::start(bool sdr) {
  if (_state == State::Running)
    return;
  wait();
  _sdr = sdr;
  std::error_code ec; // (a release has a path relative to fpvnow; an absolute one stays as it is)
  const std::string script = (std::filesystem::read_symlink("/proc/self/exe", ec).parent_path() / FPVNOW_MT_SDR / "tools" / (sdr ? "sdr-up.sh" : "sdr-down.sh")).string();
  if (access(script.c_str(), X_OK) != 0) {
    std::lock_guard<std::mutex> l(_m);
    _message = script + " is not there (docs/build.md: A MediaTek card)";
    _state = State::Failed;
    return;
  }
  // An MT7921AU's Wi-Fi driver holds a part of the card's: the script would stop half way, with Wi-Fi and Bluetooth off
  if (sdr && std::filesystem::exists("/sys/module/mt7921u", ec)) {
    std::lock_guard<std::mutex> l(_m);
    _message = "the driver of a USB MT7921AU is in its way. Unplug that adapter, then: sudo modprobe -r mt7921u";
    _state = State::Failed;
    return;
  }
  _state = State::Running;
  _t = std::thread([this, script] {
    // (without passwordless sudo: "a password is required", the last line; the submodule's path: no quote)
    std::string last;
    const int code = run_script("'" + script + "'", _sdr ? "sdr-up" : "sdr-down", [&](const std::string &l) { last = l; });
    std::lock_guard<std::mutex> l(_m);
    _message = last;
    _state = code == 0 ? State::Done : State::Failed;
  });
}

namespace {
// The card left with no driver (a switch to SDR mode stopped half way): how to get Wi-Fi and Bluetooth back
constexpr const char *kBack = "sudo modprobe -a mt7921e btusb; sudo rfkill unblock bluetooth brings Wi-Fi and Bluetooth back";
} // namespace

bool MtCard::on() const { return !_switching && wsdr::mt_card_pid() != 0; }

std::unique_ptr<Adapter> MtCard::open(int slot, double gain_db, const kp::PictureOpts &opts, Picture &pic) { // (its chip's own gain control)
  const uint16_t pid = wsdr::mt_card_pid();
  if (!pid)
    throw std::runtime_error("it is not in SDR mode");
  return std::make_unique<Adapter>(slot, pid, nullptr, 0, true, gain_db, opts, pic);
}

MtCard::~MtCard() {
  _mode.wait(); // (a switch under way: its end)
  over();
  if (_ours) { // back to Wi-Fi
    _mode.start(false);
    _mode.wait();
    if (_mode.state() == MtMode::State::Failed)
      std::fprintf(stderr, "%s did not switch back to Wi-Fi: %s\n", name.c_str(), _mode.message().c_str());
  }
  if (mt_card().empty())
    std::fprintf(stderr, "%s has no driver now, so no Wi-Fi: %s\n", name.c_str(), kBack);
}

void MtCard::want(bool sdr) {
  if (!_switching && (sdr ? !on() : _ours))
    _mode.start(sdr), _switching = true;
}

bool MtCard::over() {
  if (!_switching || _mode.state() == MtMode::State::Running)
    return false;
  _switching = false;
  _ours = mt_sdr_module();
  return true;
}

bool MtCard::settle() { return over() && _mode.state() == MtMode::State::Done; }

std::string MtCard::words() const {
  if (_mode.state() == MtMode::State::Running)
    return _mode.to_sdr() ? "Taking it from Wi-Fi ..." : "Giving it back to Wi-Fi ...";
  if (_mode.state() == MtMode::State::Failed)
    return mt_card().empty() ? "It has no driver now, so no Wi-Fi: " + std::string(kBack) + ". (" + _mode.message() + ")"
                             : std::string(_mode.to_sdr() ? "It did not switch to SDR mode: " : "It did not switch back to Wi-Fi: ") + _mode.message();
  return on() ? "" : "No Wi-Fi or Bluetooth while used";
}

} // namespace fpv
