// SPDX-License-Identifier: GPL-2.0-only
#include "link_process.h"

#include <fcntl.h>
#include <glib.h>
#include <sched.h>
#include <signal.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <vector>

#include "decode.h"
#include "h265.h"
#include "settings.h"

namespace fpv {
namespace {

// A ground waits longer than its camera before it sends, the longer the further the camera: set for this many km, as
// now-studio does (now_link --range-km)
constexpr const char *kRangeKm = "15";
constexpr double kEndS = 3; // asked to end, and still there after this long: killed

std::string key_file() { return config_dir() + "/camera_key"; }

} // namespace

std::string link_key(const std::string &typed) {
  if (typed.size() == 32 && std::all_of(typed.begin(), typed.end(), [](unsigned char c) { return std::isxdigit(c); }))
    return typed;
  if (typed.size() < 8 || typed.size() > 63 || std::any_of(typed.begin(), typed.end(), [](char c) { return c < 0x20 || c > 0x7E; }))
    return "";
  const std::string s = "waybeam-now:" + typed;
  gchar *sum = g_compute_checksum_for_string(G_CHECKSUM_SHA256, s.data(), static_cast<gssize>(s.size()));
  const std::string key(sum, 32);
  g_free(sum);
  return key;
}

bool save_link_key(const std::string &typed) {
  const std::string key = link_key(typed), tmp = key_file() + ".tmp";
  if (key.empty())
    return false;
  std::error_code ec;
  std::filesystem::create_directories(config_dir(), ec);
  unlink(tmp.c_str());
  const int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
  if (fd < 0)
    return false;
  const bool ok = write(fd, key.data(), key.size()) == static_cast<ssize_t>(key.size());
  return (close(fd) == 0) && ok && std::rename(tmp.c_str(), key_file().c_str()) == 0;
}

void forget_link_key() { unlink(key_file().c_str()); }
bool has_link_key() { return access(key_file().c_str(), R_OK) == 0; }

LinkProcess::LinkProcess(Config c, std::string video_out, const std::atomic<bool> &stop)
    : _stop(stop), _want(c), _video(std::move(video_out)), _live_name("@fpvnow-live-" + std::to_string(getpid())), _dir(config_dir() + "/link") {
  _live_fd = bind_datagrams(_live_name);
  std::error_code ec;
  std::filesystem::create_directories(_dir, ec); // (its state and its output; one that fails: said by now_link's start)
}

LinkProcess::~LinkProcess() {
  if (_pid > 0) {
    kill(_pid, SIGTERM);
    const double t = now_s();
    while (waitpid(_pid, nullptr, WNOHANG) == 0) {
      if (now_s() > t + kEndS)
        kill(_pid, SIGKILL);
      usleep(10000);
    }
  }
  close(_live_fd);
}

void LinkProcess::tick() {
  read_live();
  const double now = now_s();
  if (_pid > 0) {
    int status = 0;
    if (waitpid(_pid, &status, WNOHANG) == _pid) {
      ended(status);
    } else if (_asked) {
      if (now > _asked_at + kEndS)
        kill(_pid, SIGKILL);
    } else if (_want != _runs) {
      kill(_pid, SIGTERM);
      _asked = true, _asked_at = now;
    }
  }
  if (_pid > 0)
    return;
  if (_finding.valid()) {
    if (_finding.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
      return;
    const std::vector<Plugged> there = _finding.get();
    _usb2 = std::any_of(there.begin(), there.end(), [](const Plugged &p) { return !p.usb3; });
    start(there);
  } else if (now >= _next) {
    // At USB 3 where the port and cable give it. The video fits in USB 2 as well, so one that stays there is used so
    _finding = std::async(std::launch::async, [this, tried = _usb2] {
      const std::vector<Plugged> there = plugged_8812bus(true);
      if (tried || std::none_of(there.begin(), there.end(), [](const Plugged &p) { return !p.usb3; }))
        return there;
      adapter_buses({}, _stop);
      return plugged_8812bus(true);
    });
  }
}

void LinkProcess::ended(int status) {
  _pid = -1;
  _live = {};
  if (_asked)
    return; // (started again at once)
  // By itself: again in a second, and each time it does not last a minute in twice as long, 30 s at most
  const double now = now_s();
  _wait = now - _started < 60 ? std::min(30., 2 * _wait) : 1;
  _next = now + _wait;
  std::ifstream err(_dir + "/now_link.err");
  std::string line, last;
  while (std::getline(err, line))
    if (!line.empty())
      last = line;
  if (WIFSIGNALED(status))
    last = "signal " + std::to_string(WTERMSIG(status)); // (its last words were about something else)
  _problem = "The link ended" + (last.empty() ? "" : ": " + last);
  std::fprintf(stderr, "now_link ended (%d), again in %.0f s: %s\n", WIFEXITED(status) ? WEXITSTATUS(status) : -1, _wait, last.c_str());
}

void LinkProcess::start(const std::vector<Plugged> &there) {
  std::error_code ec;
  const std::string program = (std::filesystem::read_symlink("/proc/self/exe", ec).parent_path() / "now_link").string();
  auto a = std::find_if(there.begin(), there.end(), [](const Plugged &p) { return p.can_open && p.usb3; });
  if (a == there.end())
    a = std::find_if(there.begin(), there.end(), [](const Plugged &p) { return p.can_open; });
  if (a == there.end() || access(program.c_str(), X_OK) != 0) {
    _problem = a != there.end() ? program + " is missing" : there.empty() ? "No RTL8812BU found: plug one in" : "The RTL8812BU cannot be opened";
    _next = now_s() + 1;
    return;
  }
  char adapter[48], id[8];
  std::snprintf(adapter, sizeof adapter, "%04x:%04x@%d-%s", a->vid, a->pid, a->bus, a->port.c_str());
  std::snprintf(id, sizeof id, "%04x", _want.camera);
  std::vector<std::string> args{program, "--adapter", adapter, "--role", "1", "--link-id", id, "--channel", std::to_string(_want.channel),
                                "--state", _dir, "--video-out", _video, "--live-out", _live_name, "--http-port", "0", "--range-km", kRangeKm};
  if (_want.tx_qdb != 0)
    args.insert(args.end(), {"--txpwr-qdb", std::to_string(_want.tx_qdb)});
  if (has_link_key())
    args.insert(args.end(), {"--psk", key_file()});
  if (!_want.retransmit)
    args.push_back("--mute");
  std::vector<char *> argv;
  for (std::string &s : args)
    argv.push_back(s.data());
  argv.push_back(nullptr);
  const int in = open("/dev/null", O_RDONLY | O_CLOEXEC);
  const int out = open((_dir + "/now_link.log").c_str(), O_WRONLY | O_CREAT | O_CLOEXEC | (_first ? O_TRUNC : O_APPEND), 0600);
  const int err = open((_dir + "/now_link.err").c_str(), O_WRONLY | O_CREAT | O_CLOEXEC | O_TRUNC, 0600);
  const pid_t me = getpid();
  const pid_t pid = fork();
  if (pid == 0) { // (only what is safe after a fork of many threads)
    prctl(PR_SET_PDEATHSIG, SIGTERM); // (this program gone, however: nothing goes on transmitting)
    if (getppid() != me)
      _exit(127);
    const sched_param normal{}; // (not this thread's real-time priority)
    sched_setscheduler(0, SCHED_OTHER, &normal);
    setpriority(PRIO_PROCESS, 0, 0);
    dup2(in, 0), dup2(out, 1), dup2(err, 2);
    close_range(3, ~0U, CLOSE_RANGE_CLOEXEC);
    execv(argv[0], argv.data());
    _exit(127);
  }
  for (const int fd : {in, out, err})
    if (fd >= 0)
      close(fd);
  if (pid < 0) {
    _problem = "The link could not be started", _next = now_s() + 1;
    return;
  }
  _pid = pid, _runs = _want, _asked = _first = false, _started = now_s();
  _problem.clear();
  _live = {};
  std::fprintf(stderr, "now_link: %s at USB %d, camera %s on channel %d, %s\n", adapter, a->usb3 ? 3 : 2, id, _want.channel,
               _want.retransmit ? "retransmission on (transmits)" : "receives only");
}

void LinkProcess::read_live() {
  char b[4096], newest[4096];
  ssize_t n, len = 0;
  while ((n = recv(_live_fd, b, sizeof b, MSG_DONTWAIT)) > 0)
    std::copy(b, b + n, newest), len = n;
  if (len == 0)
    return;
  const nlohmann::json j = nlohmann::json::parse(newest, newest + len, nullptr, false);
  if (!j.is_object())
    return;
  const auto text = [&](const char *k) { return j.contains(k) && j[k].is_string() ? j[k].get<std::string>() : std::string(); };
  Live l;
  l.known = true;
  l.up = j.contains("up") && j["up"] == true;
  l.key = text("km") == "unknown" ? "" : text("km");
  l.other_ground = text("view_only_why") == "other_ground";
  if (const auto r = j.find("per_s"); r != j.end() && r->is_object()) {
    const auto figure = [&](const char *k) -> std::optional<double> {
      const auto v = r->find(k);
      return v != r->end() && v->is_number() ? std::optional(v->get<double>()) : std::nullopt;
    };
    l.received = figure("received"), l.lost = figure("lost_pct"), l.repaired = figure("fec_pct"), l.rssi = figure("rssi_dbm");
  }
  _live = l, _live_at = now_s();
}

LinkProcess::Live LinkProcess::live() const { return now_s() - _live_at < 0.5 ? _live : Live{}; }

} // namespace fpv
