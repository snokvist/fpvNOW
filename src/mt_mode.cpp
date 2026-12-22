// SPDX-License-Identifier: GPL-2.0-only
#include "mt_mode.h"

#include <unistd.h>

#include <cstdio>
#include <filesystem>
#include <fstream>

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

} // namespace fpv
