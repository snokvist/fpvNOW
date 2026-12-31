// SPDX-License-Identifier: GPL-2.0-only
#include "mt_mode.h"

#include <sys/file.h>
#include <sys/mman.h>
#include <unistd.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <stdexcept>

#include "decode.h"
#include "mt_chip.h"
#include "settings.h"

namespace fpv {

std::string mt_card(std::string *at, bool anywhere) {
  std::error_code ec;
  for (std::filesystem::directory_iterator it("/sys/bus/pci/devices", ec), end; !ec && it != end; it.increment(ec)) {
    std::string maker, id;
    std::getline(std::ifstream(it->path() / "vendor"), maker), std::getline(std::ifstream(it->path() / "device"), id);
    const char *name = maker != "0x14c3" ? "" : id == "0x0616" || id == "0x7922" ? "MT7922" : id == "0x7961" || id == "0x0608" ? "MT7921" : "";
    std::error_code none;
    if (!*name || (!anywhere && std::filesystem::read_symlink(it->path() / "driver", none).filename() != "mt7921e"))
      continue;
    if (at)
      *at = it->path().filename();
    return name;
  }
  return "";
}

bool mt_sdr_module() {
  std::error_code ec;
  return std::filesystem::exists("/sys/module/mt7921_common/parameters/sdr", ec);
}

// A script of waybeam-sdr's (a release has a path relative to fpvnow; an absolute one stays as it is)
static std::string tool(const char *name, const std::string &dir = FPVNOW_MT_SDR "/tools") {
  std::error_code ec;
  return (std::filesystem::read_symlink("/proc/self/exe", ec).parent_path() / dir / name).string();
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
  const char *which = sdr ? "sdr-up.sh" : "sdr-down.sh";
  const std::string script = _dir.empty() ? tool(which) : tool(which, _dir);
  if (access(script.c_str(), X_OK) != 0) {
    std::lock_guard<std::mutex> l(_m);
    _message = _lacks.empty() ? script + " is not there (docs/build.md: A MediaTek card)" : _lacks;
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
// The card left with no driver (a switch to SDR mode stopped half way): how to get Wi-Fi and Bluetooth back, a USB adapter's too
std::string how_back() { return "sudo '" + tool("sdr-down.sh") + "' brings Wi-Fi and Bluetooth back"; }
std::string beside(const char *file) { // fpvnow
  std::error_code ec;
  return (std::filesystem::read_symlink("/proc/self/exe", ec).parent_path() / file).string();
}
} // namespace

MtCard::MtCard(const std::string &name, std::string at) : Card(name, "MT", "the whole band"), _at(std::move(at)), _fd(memfd_create("fpvnow-mt", MFD_CLOEXEC)) {
  std::error_code ec;
  _can_carry = _fd >= 0 && std::filesystem::exists("/sys/bus/pci/devices/" + _at + "/iommu_group", ec) && (beside("") + config_dir()).find('\'') == std::string::npos;
  for (const char *f : {"mt_link.sh", "mt7921_run.sh", "pcie_vfio_bind.sh"})
    _can_carry = _can_carry && access(beside(f).c_str(), R_OK) == 0;
  _away = mt_card().empty(), _from = steady_s();
}

bool MtCard::on() const { return _linking ? !_stopping : !_switching && wsdr::mt_card_pid() != 0; }

bool MtCard::can_link() const { return _linking || _ours || (_away ? steady_s() < _from + 10 : !mt_sdr_module()); } // (10: back from a crash by then)

bool MtCard::link(const std::vector<std::string> &args) {
  if (_linking || _switching || _ours) { // (from another job: back with Wi-Fi first)
    if (_mode.state() != MtMode::State::Failed)
      want(false);
    return false;
  }
  if (_away) // (settle() says when it is back)
    return false;
  if (_run.joinable())
    _run.join();
  _said = mt_sdr_module() ? "Another program has it in SDR mode" : "";
  if (!_said.empty())
    return false;
  flock(_fd, LOCK_EX); // (nobody else's: the last run is over)
  const std::string out = config_dir() + "/card";
  std::error_code ec;
  std::filesystem::create_directories(out, ec);
  for (const char *f : {"/out.ndjson", "/err.txt"}) // (root's, in our folder: this run's only)
    std::filesystem::remove(out + f, ec);
  std::string cmd = "/bin/bash '" + beside("mt_link.sh") + "' " + _at + " " + std::to_string(getpid()) + " " + std::to_string(_fd) + " '" + out + "'";
  for (const std::string &a : args)
    cmd += " '" + a + "'"; // (none has a ': _can_carry)
  _stopping = false, _linking = true;
  _run = std::thread([this, cmd, err = out + "/err.txt"] {
    std::string script, why; // (the script's last words, the program's)
    const int code = run_script(cmd, name.c_str(), [&](const std::string &l) {
      script = l;
      if (l.rfind("restored:", 0) != 0 && l.rfind("back:", 0) != 0) // (on its way back to Wi-Fi: not why)
        why = l;
    });
    std::ifstream in(err);
    if (in) // (it ran: its own words only)
      why.clear();
    for (std::string s; std::getline(in, s);)
      if (says_why(s))
        why = s;
    if (code == 75) // (EX_TEMPFAIL: not taken)
      _said = script;
    else if (mt_card().empty())
      _said = "It could not be given back to Wi-Fi: restart the computer. (" + script + ")";
    else if (!_stopping)
      _said = "It stopped, and is back with Wi-Fi" + (!why.empty() ? ": " + why : code ? ": it ended with " + std::to_string(code) : "");
    flock(_fd, LOCK_UN);
    _linking = false;
  });
  return true;
}

std::unique_ptr<Adapter> MtCard::open(int slot, double gain_db, const kp::PictureOpts &opts, Picture &pic) { // (its chip's own gain control)
  const uint16_t pid = wsdr::mt_card_pid();
  if (!pid)
    throw std::runtime_error("it is not in SDR mode");
  return std::make_unique<Adapter>(slot, pid, nullptr, 0, true, gain_db, opts, pic);
}

MtCard::~MtCard() {
  if (_linking)
    want(false);
  if (_run.joinable())
    _run.join(); // (back with Wi-Fi)
  if (_fd >= 0)
    close(_fd);
  _mode.wait(); // (a switch under way: its end)
  over();
  if (_ours) { // back to Wi-Fi
    _mode.start(false);
    _mode.wait();
    if (_mode.state() == MtMode::State::Failed)
      std::fprintf(stderr, "%s did not switch back to Wi-Fi: %s\n", name.c_str(), _mode.message().c_str());
  }
  if (!_away && mt_card().empty())
    std::fprintf(stderr, "%s has no driver now, so no Wi-Fi: %s\n", name.c_str(), how_back().c_str());
}

void MtCard::want(bool sdr) {
  if (_linking) { // (that ends first: settle() says when)
    _stopping = true, flock(_fd, LOCK_UN);
    return;
  }
  if (sdr)
    _said.clear(); // (the link's: another job now)
  if (!_away && !_switching && (sdr ? !on() : _ours))
    _mode.start(sdr), _switching = true;
}

bool MtCard::over() {
  if (!_switching || _mode.state() == MtMode::State::Running)
    return false;
  _switching = false;
  _ours = mt_sdr_module();
  return true;
}

bool MtCard::settle() {
  if (_away && !mt_card().empty())
    return _away = false, true;
  if (!_linking && _stopping.exchange(false))
    return true;
  return over() && _mode.state() == MtMode::State::Done;
}

std::string MtCard::words() const {
  if (_linking)
    return _stopping ? "Giving it back to Wi-Fi ..." : "";
  if (_away)
    return "Another program has it, or it is on its way back to Wi-Fi";
  if (!_said.empty())
    return _said;
  if (_mode.state() == MtMode::State::Running)
    return _mode.to_sdr() ? "Taking it from Wi-Fi ..." : "Giving it back to Wi-Fi ...";
  if (_mode.state() == MtMode::State::Failed)
    return mt_card().empty() ? "It has no driver now, so no Wi-Fi: " + how_back() + ". (" + _mode.message() + ")"
                             : std::string(_mode.to_sdr() ? "It did not switch to SDR mode: " : "It did not switch back to Wi-Fi: ") + _mode.message();
  return on() ? "" : "No Wi-Fi or Bluetooth while used";
}

} // namespace fpv
