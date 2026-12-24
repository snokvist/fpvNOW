// SPDX-License-Identifier: GPL-2.0-only
#include "pci_card.h"

#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <stdexcept>

#include "decode.h"
#include "pci_feed.h"
#include "settings.h"

namespace fpv {
namespace {

// The runner's note of a run: there while one goes on, and left where the card could not be given back
constexpr const char *kState = "/run/devourer-direct.json";

std::string beside(const char *file) { // fpvnow
  std::error_code ec;
  return (std::filesystem::read_symlink("/proc/self/exe", ec).parent_path() / file).string();
}
std::string line_of(const std::filesystem::path &p) {
  std::string s;
  std::getline(std::ifstream(p), s);
  return s;
}
bool held() { // by a run that is not ours, or not given back
  std::error_code ec;
  return std::filesystem::exists(kState, ec);
}

} // namespace

std::string PciCard::find() {
  std::error_code ec;
  const std::string run = beside("pcie_direct_run.py");
  if (access(beside("pci_rx").c_str(), X_OK) != 0 || access(run.c_str(), R_OK) != 0 || run.find('\'') != std::string::npos)
    return "";
  for (std::filesystem::directory_iterator it("/sys/bus/pci/devices", ec), end; !ec && it != end; it.increment(ec))
    if (line_of(it->path() / "vendor") == "0x10ec" && line_of(it->path() / "device") == "0xc822")
      return it->path().filename();
  return "";
}

PciCard::PciCard(std::string address) : _address(std::move(address)) {}

PciCard::~PciCard() {
  want(false);
  if (_run.joinable())
    _run.join(); // (the card back to Wi-Fi)
  if (!_said.empty())
    std::fprintf(stderr, "%s: %s\n", name().c_str(), words().c_str());
  if (_feed)
    munmap(_feed, sizeof(PciFeed));
  if (_fd >= 0)
    close(_fd);
}

bool PciCard::on() const { return _running && !_stopping && _feed->put.load(std::memory_order_acquire) > 0; }

std::unique_ptr<Adapter> PciCard::open(int slot, double gain_db, const kp::PictureOpts &opts, Picture &pic) {
  if (!on())
    throw std::runtime_error("it gives no samples");
  return std::make_unique<Adapter>(slot, *_feed, gain_db, opts, pic);
}

void PciCard::want(bool on) {
  if (!on) {
    if (_running)
      _feed->stop = 1, _stopping = true;
    return;
  }
  if (_running)
    return;
  if (_run.joinable())
    _run.join();
  if (!_feed) { // (sealed: pci_rx, as root, wants to know that it stays this long)
    _fd = memfd_create("fpvnow-pci", MFD_CLOEXEC | MFD_ALLOW_SEALING);
    void *m = _fd >= 0 && ftruncate(_fd, sizeof(PciFeed)) == 0 && fcntl(_fd, F_ADD_SEALS, F_SEAL_SHRINK | F_SEAL_GROW) == 0
                  ? mmap(nullptr, sizeof(PciFeed), PROT_READ | PROT_WRITE, MAP_SHARED, _fd, 0) : MAP_FAILED;
    if (m == MAP_FAILED) {
      _said = "no memory for its samples";
      return;
    }
    _feed = static_cast<PciFeed *>(m); // (zeros: a valid start)
    _feed->want_hz = 5805e6, _feed->want_gain = 20;
  }
  _said.clear();
  if (held())
    return;
  _feed->put = 0, _feed->stop = 0;
  _stopping = _was = false, _running = true;
  _run = std::thread([this] { run(); });
}

void PciCard::run() {
  const std::string out = config_dir() + "/card";
  std::error_code ec;
  std::filesystem::create_directories(out, ec);
  for (const char *f : {"/out.ndjson", "/err.txt"}) // (root's, in our folder: pci_rx's output, this run's only)
    std::filesystem::remove(out + f, ec);
  if (out.find('\'') != std::string::npos) {
    std::lock_guard<std::mutex> l(_m);
    _said = "it cannot write to " + out, _running = false;
    return;
  }
  // (--offline: it may be the only network, as the row says; --secs: a day, else it ends by itself after 20 s. exec,
  // setsid: a Ctrl+C for fpvNOW does not reach it, fpvNOW then ends it as ever)
  const std::string cmd = std::string("exec setsid -w ") + (geteuid() == 0 ? "" : "sudo -n ") + "python3 -B '" + beside("pcie_direct_run.py") + "' run " + _address +
                          " --offline --secs 86400 --out '" + out + "' -- '" + beside("pci_rx") + "' " + _address + " " + std::to_string(getpid()) + " " + std::to_string(_fd) + " 2>&1";
  std::string said;
  int code = -1;
  if (FILE *p = popen(cmd.c_str(), "r")) {
    char line[512];
    while (std::fgets(line, sizeof line, p)) {
      std::fprintf(stderr, "RTL8822CE: %s", line);
      std::string s = line;
      while (!s.empty() && (s.back() == '\n' || s.back() == '\r'))
        s.pop_back();
      if (s.size() > 9 && s[2] == ':' && s[5] == ':') // (its clock)
        s.erase(0, 9);
      if (!s.empty() && s != "restored" && s.rfind("driver ", 0) != 0 && s.rfind("other default", 0) != 0)
        said = s;
    }
    code = pclose(p);
  }
  if (!held()) { // (back with Wi-Fi: pci_rx's own last line says more)
    std::ifstream err(out + "/err.txt");
    for (std::string s; std::getline(err, s);)
      if (!s.empty())
        said = s;
  }
  std::lock_guard<std::mutex> l(_m);
  _said = code == 0 ? "" : said.empty() ? "the runner ended with " + std::to_string(code) : said;
  _running = false;
}

// Over: the samples come, or it is back with Wi-Fi after it was asked to be
bool PciCard::settle() {
  if (on() && !_was)
    return _was = true;
  if (!_running && _stopping) {
    _stopping = _was = false;
    return true;
  }
  return false;
}

std::string PciCard::words() const {
  if (on())
    return "";
  if (_running)
    return _stopping ? "Giving it back to Wi-Fi ..." : "Taking it from Wi-Fi ...";
  std::lock_guard<std::mutex> l(_m);
  if (held())
    return "Another program has it, or it could not be given back to Wi-Fi: then restart the computer." + (_said.empty() ? "" : " (" + _said + ")");
  if (!_said.empty())
    return "It stopped, and is back with Wi-Fi: " + _said;
  return "The computer's Wi-Fi. A job takes it from Wi-Fi (none until Off again, or fpvNOW ends; no sleep either); needs root or passwordless sudo";
}

} // namespace fpv
