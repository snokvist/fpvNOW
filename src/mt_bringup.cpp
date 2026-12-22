// SPDX-License-Identifier: GPL-2.0-only
#include "mt_bringup.h"

#include <pwd.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <vector>

namespace fpv {

namespace {

std::string read_line(const std::filesystem::path &p) {
  std::string s;
  std::getline(std::ifstream(p), s);
  return s;
}

} // namespace

std::string mt_card() {
  std::error_code ec;
  for (std::filesystem::directory_iterator it("/sys/bus/pci/drivers/mt7921e", ec), end; !ec && it != end; it.increment(ec)) {
    const std::string id = read_line(it->path() / "device");
    if (id == "0x0616" || id == "0x7922")
      return "MT7922";
    if (id == "0x7961" || id == "0x0608")
      return "MT7921";
  }
  return "";
}

std::string MtBringup::script() const {
  std::vector<std::string> dirs;
  if (const char *x = std::getenv("FPVNOW_MT_SDR"); x && *x)
    dirs.push_back(x);
  if (const char *h = std::getenv("HOME"); h && *h)
    dirs.push_back(std::string(h) + "/mt-wifi-sdr");
  if (const char *u = std::getenv("SUDO_USER"); u && *u)
    if (const passwd *pw = getpwnam(u))
      dirs.push_back(std::string(pw->pw_dir) + "/mt-wifi-sdr");
  for (const std::string &d : dirs)
    if (access((d + "/tools/sdr-up.sh").c_str(), X_OK) == 0)
      return d + "/tools/sdr-up.sh";
  return "";
}

std::string MtBringup::message() const {
  std::lock_guard<std::mutex> l(_m);
  return _message;
}

MtBringup::~MtBringup() {
  if (_t.joinable())
    _t.join();
}

void MtBringup::start() {
  if (_state == State::Running)
    return;
  if (_t.joinable())
    _t.join();
  const std::string up = script();
  const auto fail = [this](const std::string &why) {
    std::lock_guard<std::mutex> l(_m);
    _message = why;
    _state = State::Failed;
  };
  if (up.empty())
    return fail("mt-wifi-sdr's tools/sdr-up.sh not found (~/mt-wifi-sdr, or FPVNOW_MT_SDR)");
  const bool root = geteuid() == 0;
  if (!root && std::system("sudo -n true >/dev/null 2>&1") != 0)
    return fail("Needs root or passwordless sudo");
  _state = State::Running;
  {
    std::lock_guard<std::mutex> l(_m);
    _message.clear();
  }
  _t = std::thread([this, up, root] {
    std::string q = "'"; // (the path, quoted for the shell)
    for (char c : up)
      q += c == '\'' ? std::string("'\\''") : std::string(1, c);
    q += "'";
    const std::string cmd = (root ? "" : "sudo -n ") + q + " 2>&1";
    std::string last;
    int code = -1;
    if (FILE *p = popen(cmd.c_str(), "r")) {
      char line[512];
      while (std::fgets(line, sizeof line, p)) {
        std::fprintf(stderr, "sdr-up: %s", line);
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
