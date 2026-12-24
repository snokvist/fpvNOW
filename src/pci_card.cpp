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
#include "receiver.h"
#include "settings.h"

namespace fpv {
namespace {

// The runner's note of a run: there while one goes on, and left where the card could not be given back
constexpr const char *kState = "/run/devourer-direct.json";

// now_link is root's there and no child of fpvNOW, which can neither end it nor have it end with itself, and it transmits:
// so it runs for as long as fpvNOW holds a pipe open. PID FD (fpvNOW's, of that pipe) PROGRAM ARGS...
constexpr const char *kGuard = R"(exec 3< /proc/$1/fd/$2 || exit 1; shift 2
"$@" 3<&- & p=$!
{ read -r _ <&3; kill $p; sleep 3; kill -9 $p; } 2>/dev/null & w=$!
exec 3<&-; wait $p; r=$?; kill $w; exit $r)";

std::string beside(const char *file) { // fpvnow
  std::error_code ec;
  return (std::filesystem::read_symlink("/proc/self/exe", ec).parent_path() / file).string();
}
std::string line_of(const std::filesystem::path &p) {
  std::string s;
  std::getline(std::ifstream(p), s);
  return s;
}
// (what the runner says once it gives the card back: not why)
bool giving_back(const std::string &s) {
  for (const char *w : {"exit ", "nothing to restore", "the card was not touched", "bus mastering off", "NOT RESTORED"})
    if (s.rfind(w, 0) == 0)
      return true;
  return false;
}
bool held() { // by a run that is not ours, or not given back
  std::error_code ec;
  return std::filesystem::exists(kState, ec);
}

} // namespace

std::string PciCard::find() {
  std::error_code ec;
  const std::string run = beside("pcie_direct_run.py");
  if (access(beside("pci_rx").c_str(), X_OK) != 0 || access(run.c_str(), R_OK) != 0 || (run + config_dir()).find('\'') != std::string::npos)
    return "";
  for (std::filesystem::directory_iterator it("/sys/bus/pci/devices", ec), end; !ec && it != end; it.increment(ec))
    if (line_of(it->path() / "vendor") == "0x10ec" && line_of(it->path() / "device") == "0xc822" && !std::filesystem::exists(it->path() / "iommu_group", ec)) // (with an IOMMU the runner refuses)
      return it->path().filename();
  return "";
}

PciCard::PciCard(std::string address) : Card("RTL8822CE", "RTL", "20 MS/s: a quarter of the band, so about a quarter of each link's packets"), _address(std::move(address)), _fd(memfd_create("fpvnow-pci", MFD_CLOEXEC)) {
  void *m = _fd >= 0 && ftruncate(_fd, sizeof(PciFeed)) == 0 ? mmap(nullptr, sizeof(PciFeed), PROT_READ | PROT_WRITE, MAP_SHARED, _fd, 0) : MAP_FAILED;
  if (m == MAP_FAILED)
    throw std::runtime_error("no shared memory for the RTL8822CE");
  _feed = static_cast<PciFeed *>(m); // (zeros: a valid start)
  _feed->want_igi = wsdr::Receiver::igi_for(20, true);
}

PciCard::~PciCard() {
  want(false);
  if (_run.joinable())
    _run.join(); // (the card back to Wi-Fi)
  if (!_said.empty() || _fault || held())
    std::fprintf(stderr, "%s: %s\n", name.c_str(), words().c_str());
  for (const int fd : _guard)
    if (fd >= 0)
      close(fd);
  munmap(_feed, sizeof(PciFeed));
  close(_fd);
}

bool PciCard::on() const { return _running && !_stopping && (_linking || _feed->put.load(std::memory_order_acquire) > 0); }

std::unique_ptr<Adapter> PciCard::open(int slot, double gain_db, const kp::PictureOpts &opts, Picture &pic) {
  return std::make_unique<Adapter>(slot, *_feed, gain_db, opts, pic);
}

void PciCard::want(bool on) {
  if (on) {
    start("'" + beside("pci_rx") + "' " + _address + " " + std::to_string(getpid()) + " " + std::to_string(_fd));
    return;
  }
  if (_guard[1] >= 0)
    close(_guard[1]), _guard[1] = -1; // (the other end stays: a guard that only starts now finds it, and ends)
  if (_running)
    _feed->stop = 1, _stopping = true;
}

bool PciCard::link(const std::vector<std::string> &args) {
  if (_running) { // (analog's receiver, or the last run: over in a moment)
    want(false);
    return false;
  }
  for (int &fd : _guard)
    if (fd >= 0)
      close(fd), fd = -1;
  if (pipe2(_guard, O_CLOEXEC) != 0)
    return false;
  std::string program = "/bin/bash -c '" + std::string(kGuard) + "' link_guard " + std::to_string(getpid()) + " " + std::to_string(_guard[0]);
  for (const std::string &a : args)
    program += " '" + a + "'"; // (none has a ': find())
  return _linking = start(program);
}

bool PciCard::start(const std::string &program) {
  if (_running)
    return false;
  if (_run.joinable())
    _run.join();
  if (_fault || held())
    return false;
  _said.clear();
  _feed->put = 0, _feed->stop = 0, _feed->want_hz = 5805e6; // (each start in the 5 GHz band: the chip is calibrated there)
  _stopping = _was = _linking = false, _running = true;
  _run = std::thread([this, program] { run(program); });
  return true;
}

void PciCard::run(const std::string &program) {
  const std::string out = config_dir() + "/card";
  std::error_code ec;
  std::filesystem::create_directories(out, ec);
  for (const char *f : {"/out.ndjson", "/err.txt"}) // (root's, in our folder: the program's output, this run's only)
    std::filesystem::remove(out + f, ec);
  // (--offline: it may be the only network, as the row says; --secs: a day, else it ends by itself after 20 s)
  const std::string cmd = "python3 -B '" + beside("pcie_direct_run.py") + "' run " + _address + " --offline --secs 86400 --out '" + out + "' -- " + program;
  std::string said, last; // (why it ended, if it did by itself; its last words)
  bool over = false;
  const int code = run_script(cmd, name.c_str(), [&](std::string s) {
    if (s.size() > 9 && s[2] == ':' && s[5] == ':') // (its clock)
      s.erase(0, 9);
    over = over || giving_back(s);
    if (!over && s.rfind("other default", 0) != 0)
      said = s;
    if (s.rfind("NOT RESTORED", 0) != 0)
      last = s;
  });
  std::ifstream err(out + "/err.txt"); // (the program's own last line says more)
  for (std::string s; std::getline(err, s);) {
    _fault = _fault || s.find("DMA FAULT") != std::string::npos;
    if (!s.empty())
      said = s;
  }
  _said = held() ? last : code == 0 || _feed->stop ? "" : said.empty() ? "the runner ended with " + std::to_string(code) : said;
  _feed->stop = 1; // (should the runner have been killed, and pci_rx run on)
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
  if (_fault)
    return "It wrote to memory it should not, and was stopped: restart the computer";
  if (held())
    return "Another program has it, or it could not be given back to Wi-Fi: then restart the computer." + (_said.empty() ? "" : " (" + _said + ")");
  if (!_said.empty())
    return "It stopped, and is back with Wi-Fi: " + _said;
  return "The computer's Wi-Fi. A job takes it from Wi-Fi (none until Off again, or fpvNOW ends; no sleep either); needs root or passwordless sudo";
}

} // namespace fpv
