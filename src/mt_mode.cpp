// SPDX-License-Identifier: GPL-2.0-only
#include "mt_mode.h"

#include <unistd.h>

#include <cstdio>
#include <cstdlib>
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
  std::string why;
  if (access(script.c_str(), X_OK) != 0)
    why = script + " is not there (git submodule update --init external/mt-wifi-sdr)";
  else if (!root && std::system("sudo -n true >/dev/null 2>&1") != 0)
    why = "needs root or passwordless sudo";
  {
    std::lock_guard<std::mutex> l(_m);
    _message = why;
  }
  if (!why.empty()) {
    _state = State::Failed;
    return;
  }
  _state = State::Running;
  _t = std::thread([this, script, root] {
    const std::string cmd = (root ? "'" : "sudo -n '") + script + "' 2>&1"; // (the submodule's path: no quote in it)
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
