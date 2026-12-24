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
  const std::string script = std::string(FPVNOW_MT_SDR) + (sdr ? "/tools/sdr-up.sh" : "/tools/sdr-down.sh");
  const bool root = geteuid() == 0;
  if (access(script.c_str(), X_OK) != 0) {
    std::lock_guard<std::mutex> l(_m);
    _message = script + " is not there (git submodule update --init external/mt-wifi-sdr)";
    _state = State::Failed;
    return;
  }
  _state = State::Running;
  _t = std::thread([this, script, root] {
    // (sudo -n without passwordless sudo: "a password is required", the last line; the submodule's path: no quote)
    // (exec: no shell left in fpvNOW's process group for a Ctrl+C to end, and so to mark the switch failed)
    const std::string cmd = std::string("exec setsid -w ") + (root ? "'" : "sudo -n '") + script + "' 2>&1";
    std::string last;
    int code = -1;
    if (FILE *p = popen(cmd.c_str(), "r")) {
      char line[512];
      while (std::fgets(line, sizeof line, p)) {
        std::fprintf(stderr, "%s: %s", _sdr ? "sdr-up" : "sdr-down", line);
        if (line[0] != '\n')
          last = line;
      }
      code = pclose(p);
    }
    while (!last.empty() && (last.back() == '\n' || last.back() == '\r'))
      last.pop_back();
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
  return std::make_unique<Adapter>(slot, pid, -1, 0, true, gain_db, opts, pic);
}

MtCard::~MtCard() {
  _mode.wait(); // (a switch under way: its end)
  over();
  if (_ours) { // back to Wi-Fi
    _mode.start(false);
    _mode.wait();
    if (_mode.state() == MtMode::State::Failed)
      std::fprintf(stderr, "%s did not switch back to Wi-Fi: %s\n", _name.c_str(), _mode.message().c_str());
  }
  if (mt_card().empty())
    std::fprintf(stderr, "%s has no driver now, so no Wi-Fi: %s\n", _name.c_str(), kBack);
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
    return _mode.to_sdr() ? "Switching it to SDR mode ..." : "Switching it back to Wi-Fi ...";
  if (_mode.state() == MtMode::State::Failed)
    return mt_card().empty() ? "It has no driver now, so no Wi-Fi: " + std::string(kBack) + ". (" + _mode.message() + ")"
                             : std::string(_mode.to_sdr() ? "It did not switch to SDR mode: " : "It did not switch back to Wi-Fi: ") + _mode.message();
  return on() ? "" : "The PC's Wi-Fi. A job switches it to SDR mode (no Wi-Fi or Bluetooth until Off again, or fpvNOW ends); needs root or passwordless sudo";
}

std::unique_ptr<Card> find_card() {
  if (const std::string mt = mt_card(); !mt.empty())
    return std::make_unique<MtCard>(mt);
  return nullptr;
}

} // namespace fpv
