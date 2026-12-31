// SPDX-License-Identifier: GPL-2.0-only
#include "link_process.h"

#include <fcntl.h>
#include <glib.h>
#include <netinet/in.h>
#include <sched.h>
#include <signal.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <vector>

#include "capabilities.h" // (waybeam-now's)
#include "card.h"
#include "decode.h"
#include "h265.h"
#include "settings.h"

namespace fpv {
namespace {

// A ground waits longer than its camera before it sends, the longer the further the camera: set for this many km, as
// now-studio does (now_link --range-km)
constexpr int kRangeKm = 15;
constexpr double kEndS = 3; // asked to end, and still there after this long: killed

std::string key_file() { return config_dir() + "/camera_key"; }

sockaddr_in local(int port) {
  sockaddr_in a{};
  a.sin_family = AF_INET, a.sin_port = htons(static_cast<uint16_t>(port)), a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  return a;
}
int free_port() {
  sockaddr_in a = local(0);
  socklen_t n = sizeof a;
  const int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
  const bool ok = bind(fd, reinterpret_cast<sockaddr *>(&a), n) == 0 && getsockname(fd, reinterpret_cast<sockaddr *>(&a), &n) == 0;
  close(fd);
  return ok ? ntohs(a.sin_port) : 0;
}
std::string usb_spec(const Plugged &p) { // as now_link takes it
  char b[16];
  std::snprintf(b, sizeof b, "%04x:%04x@", p.vid, p.pid);
  return b + p.place();
}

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

std::string save_link_key(const std::string &typed) {
  const std::string key = link_key(typed), tmp = key_file() + ".tmp";
  if (key.empty())
    return "Not a key: a passphrase has 8 to 63 characters";
  std::error_code ec;
  std::filesystem::create_directories(config_dir(), ec);
  unlink(tmp.c_str());
  const int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
  const bool ok = fd >= 0 && write(fd, key.data(), key.size()) == static_cast<ssize_t>(key.size()) && fsync(fd) == 0;
  if (fd >= 0)
    close(fd);
  return ok && std::rename(tmp.c_str(), key_file().c_str()) == 0 ? "" : "The key could not be saved";
}

void forget_link_key() { unlink(key_file().c_str()); }
bool has_link_key() { return access(key_file().c_str(), R_OK) == 0; }

LinkProcess::LinkProcess(Config c, std::string video_out)
    : _want(c), _video(std::move(video_out)), _live_name("@fpvnow-live-" + std::to_string(getpid())), _dir(config_dir() + "/link") {
  _live_fd = bind_datagrams(_live_name);
  std::error_code ec;
  std::filesystem::create_directories(_dir, ec); // (its state and its output; one that fails: said by now_link's start)
}

LinkProcess::~LinkProcess() {
  _stop = _help_stop = true;
  if (_on)
    _on->want(false);
  // (its second adapter is free for analog only then; a card that hangs on its way back is not waited for)
  for (const double end = (_asked ? _asked_at : steady_s()) + 5; _on && _on->linking() && steady_s() < end;)
    usleep(10000);
  if (_pid > 0) {
    kill(_pid, SIGTERM);
    const double t = steady_s();
    while (waitpid(_pid, nullptr, WNOHANG) == 0) {
      if (steady_s() > t + kEndS)
        kill(_pid, SIGKILL);
      usleep(10000);
    }
  }
  close(_live_fd);
}

std::string LinkProcess::ask(const std::string &request) const {
  std::string r;
  if (port().empty())
    return r;
  const int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
  const timeval tv{0, 300000};
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
  const sockaddr_in a = local(_port);
  const std::string q = request + " HTTP/1.0\r\nHost: 127.0.0.1\r\nX-Waybeam: 1\r\n\r\n"; // (the last two: /set wants them)
  if (connect(fd, reinterpret_cast<const sockaddr *>(&a), sizeof a) == 0 && send(fd, q.data(), q.size(), MSG_NOSIGNAL) > 0) {
    char b[8192];
    for (ssize_t n; (n = recv(fd, b, sizeof b, 0)) > 0;)
      r.append(b, static_cast<size_t>(n));
  }
  close(fd);
  const size_t body = r.find("\r\n\r\n");
  return r.size() > 9 && r[9] == '2' && body != std::string::npos ? r.substr(body + 4) : ""; // ("HTTP/1.1 200 ...")
}

void LinkProcess::set(const Config &c) {
  if (c == _want)
    return;
  _want = c, _next = _card_from = 0; // (at once, not after a failed start's wait)
  if (_pid > 0)
    _runs.card = c.card; // (whether the card may: nothing to a link on a USB adapter)
  Config live = _runs;
  live.tx_qdb = c.tx_qdb;
  if (live == c && !ask("POST /txpwr?qdb=" + std::to_string(c.tx_qdb)).empty())
    _runs = c;
}

void LinkProcess::scan() {
  if (!_scan.running && !ask("POST /scan").empty())
    _scan = {}, _scan.running = true;
}

void LinkProcess::read_scan() {
  const nlohmann::json j = nlohmann::json::parse(ask("GET /scan"), nullptr, false);
  try {
    const bool done = j.at("state") == "done";
    if (done && j.at("seq") == _scan_seq) // (the one before: this one has not begun)
      return;
    _scan.step = j.value("i", 0) + 1, _scan.steps = j.at("n");
    if (done)
      _scan.running = false, _scan.done = true, _scan_seq = j.at("seq"), _scan.at = steady_s();
    _scan.found.clear(); // (what it has so far)
    _scan.busy.assign(std::size(kCameraChannels), -1);
    if (const auto occ = j.find("occ"); occ != j.end())
      for (const auto &o : *occ)
        if (const auto k = std::find(std::begin(kCameraChannels), std::end(kCameraChannels), o.at("ch").get<int>()); k != std::end(kCameraChannels) && o.at("busy_pct").is_number())
          _scan.busy[static_cast<size_t>(k - std::begin(kCameraChannels))] = o.at("busy_pct");
    for (const auto &h : j.at("hits"))
      _scan.found.push_back({std::stoi(h.at("id").get<std::string>(), nullptr, 16), h.at("ch"), h.at("width"), h.at("rssi"), h.at("km"), h.at("view_only_why") == "other_ground"});
  } catch (const std::exception &) { // (no answer: asked again at the next tick)
  }
}

void LinkProcess::setting(const std::string &name, const std::string &value) {
  if (busy())
    return;
  const int n = std::atoi(ask("POST /set?" + name + "=" + value).c_str());
  _said = n > 0 ? "Asking the camera" : "Not sent: the link is busy or not both ways. Try again";
  if (n <= 0)
    return;
  const auto below = [&](const char *k) { // (one not said: taken as lower, the careful side)
    const auto i = _live.settings.find(k);
    return i == _live.settings.end() || std::atoi(value.c_str()) < std::atoi(i->second.c_str());
  };
  _ask = {n, name, value}, _ask.at = steady_s();
  _ask.lower = value != "0" && (below("txpwr_qdb") || below("txpwr_saved")); // (the first can be on trial itself; full power is never lower)
}

// What the camera says of the setting asked for. It answers with the request's number, so an older answer is not taken for it
void LinkProcess::follow_setting(bool picture, bool clean) {
  if (!busy())
    return;
  const double now = steady_s();
  const Live l = live();
  const auto says = [&](const char *k) {
    const auto i = l.settings.find(k);
    return i != l.settings.end() ? i->second : std::string();
  };
  const auto over = [&](const std::string &words) { _ask = {}, _said = words; };
  const bool keep = _ask.name == "txpwr_keep";
  // Kept by what the camera has saved: also where now_link's answer to the keep was lost
  if ((keep || _ask.trying) && says("txpwr_saved") == _ask.value && says("trial").empty() && says("st") != "applying")
    return over("The new transmit power is kept");
  if (says("n") == std::to_string(_ask.n)) {
    const std::string st = says("st"), why = says("why");
    _ask.seen = true;
    if (st == "ok")
      return over(keep ? "The new transmit power is kept" : "");
    if (st == "back" || why == "no_trial")
      return over("The camera went back to its old transmit power: the link or the picture did not hold");
    if (st == "refused")
      return over(why == "no_card"  ? "The camera has no memory card"
                  : why == "moving" ? "Not while the camera changes channel: try again"
                  : why == "trial"  ? "Not while a transmit power is being tried: try again in 20 s"
                  : why == "busy"   ? "The camera is busy: try again"
                  : why == "limit"  ? "More than the limit set on the camera"
                                    : "The camera refused it" + (why.empty() ? "" : " (" + why + ")"));
    if (st == "trying" && !_ask.trying) {
      _ask.trying = true, _ask.at = _ask.good = now;
      _said = "Trying the new transmit power: kept after 10 s of good picture, else the camera goes back by itself";
    }
  }
  if (_ask.trying) {
    if (!l.up || !picture || (_ask.lower && !clean)) // (a higher one is asked for because the picture is bad)
      _ask.good = now;
    // Kept only while the camera says the trial is on, which it can leave out for a moment: "back" is what ends it. The
    // power asked for, not the one read back: the chip may round it
    if (now > _ask.good + 10 && !says("trial").empty()) {
      if (const int n = std::atoi(ask("POST /set?txpwr_keep=" + _ask.value).c_str()); n > 0)
        _ask = {n, "txpwr_keep", _ask.value}, _ask.at = now;
      else
        _ask.good += 1; // (not sent: again in a second)
    }
  }
  if (now > _ask.at + (_ask.seen ? 30 : 3))
    over(keep            ? "Not known whether the camera kept the new transmit power: look at it here in a moment"
         : _ask.trying ? "The new transmit power was not kept: the link or the picture did not hold"
                       : "The camera did not answer: try again");
}

void LinkProcess::reap(double now) {
  if (_pid > 0) {
    int status = 0;
    if (waitpid(_pid, &status, WNOHANG) == _pid) {
      _pid = -1;
      std::ifstream err(_dir + "/now_link.err");
      std::string last;
      for (std::string line; std::getline(err, line);)
        if (says_why(line))
          last = line;
      if (WIFSIGNALED(status))
        last = "signal " + std::to_string(WTERMSIG(status)); // (its last words were about something else)
      ended("The link ended" + (last.empty() ? "" : ": " + last));
      if (!_asked)
        _card_from = now + 5; // (an adapter with a loose plug is back before that)
    } else if (_asked && now > _asked_at + kEndS) {
      kill(_pid, SIGKILL);
    }
  } else if (_on && !_on->linking()) {
    if (!_asked) // (soon: it would take the card from Wi-Fi again and again, so not before something is changed; else an adapter on USB first)
      _card_from = now < _started + 30 ? 1e18 : now + 5;
    ended(_on->name + ": " + _on->words()), _on = nullptr;
  }
}

void LinkProcess::ask_to_end(double now) {
  if (_asked || (_pid <= 0 && !_on))
    return;
  _on ? _on->want(false) : static_cast<void>(kill(_pid, SIGTERM));
  _asked = true, _asked_at = now;
}

bool LinkProcess::let_go() {
  const double now = steady_s();
  _help_stop = true;
  ask_to_end(now), reap(now);
  const auto over = [](const auto &f) { return !f.valid() || f.wait_for(std::chrono::seconds(0)) == std::future_status::ready; };
  return ((_pid <= 0 && !_on) || now > _asked_at + 15) && over(_helper) && over(_finding); // (15: a card that hangs)
}

void LinkProcess::tick(bool picture, bool clean) {
  read_live();
  follow_setting(picture, clean);
  // (not one on trial; an adapter without 10 says nothing about the camera's, unless it hears it)
  const int width = _live.moving_to == 0 && (_live.has_10 || _live.received.value_or(0) > 0) ? _live.width : _want.width;
  if (_live_at > _started && _live.channel > 0 && _want.camera == _runs.camera && _want.channel == _runs.channel && _want.width == _runs.width &&
      (_live.channel != _want.channel || width != _want.width)) { // (a move or a change of width that held)
    _want.channel = _runs.channel = _live.channel, _want.width = _runs.width = width;
    for (Camera &c : _scan.found) // (it is not where the scan saw it any more)
      if (c.id == _want.camera)
        c.channel = _live.channel, c.width = width;
  }
  if (_scan.running)
    read_scan();
  const double now = steady_s();
  reap(now);
  if (_want != _runs)
    ask_to_end(now);
  if (_pid > 0 || _on)
    return help(now);
  if (_helper.valid()) { // (one look at a time: both would switch an adapter to USB 3)
    _help_stop = true;
    if (_helper.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
      return;
    _helper = {};
  }
  if (_finding.valid()) {
    if (_finding.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
      return;
    const std::vector<Plugged> there = _finding.get();
    _usb2 = std::any_of(there.begin(), there.end(), [](const Plugged &p) { return !p.usb3 && p.model == "RTL8812BU"; });
    start(there);
  } else if (now >= _next) {
    // At USB 3 where the port and cable give it. The video fits in USB 2 as well, so one that stays there is used so
    _finding = std::async(std::launch::async, [this, tried = _usb2] {
      if (!tried)
        usb3_8812bus({}, _stop); // (nothing to do with each at USB 3)
      const std::vector<Plugged> there = plugged_digital(true);
      _camera_only = there.empty() ? plugged_camera_only() : "";
      return there;
    });
  }
}

// The link goes on without its second adapter: one that was unplugged and is back, or was plugged in later, is given to
// now_link as it runs, at USB 3 where that can be had. So the picture does not stop for it
void LinkProcess::help(double now) {
  if (_helper.valid()) {
    if (_helper.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
      return;
    Look look = _helper.get();
    const std::vector<Plugged> &there = look.there;
    const Plugged *p = helper_adapter(there, _on_port);
    _help_usb2 = std::move(look.stayed);
    _help_next = now + 1;
    _help_none = std::all_of(there.begin(), there.end(), [&](const Plugged &q) { return q.place() == _on_port; }) ? _help_at : "";
    if (p)
      found(there); // (one that came since the start is in the menu too)
    if (!p)
      _help_wait = 0;
    else if (!_asked && !live().second) {
      const bool taken = !ask("POST /ear?adapter=" + usb_spec(*p)).empty();
      _help_wait = std::clamp(2 * _help_wait, 8., 30.); // (it is up after some 1.5 s; one that fails is not reset again and again)
      _help_next = now + _help_wait;
      std::fprintf(stderr, "now_link: %s at USB %s %s\n", usb_spec(*p).c_str(), p->usb3 ? "3" : "2", taken ? "is to help" : "is not taken to help");
    }
    return;
  }
  const Live l = live();
  if (l.second)
    _help_wait = 0;
  if (_asked || !l.known || _live_at < _started || l.second || // (not what the one before said last)
       _want.adapters < 2 || _scan.running || now < _help_next)
    return;
  _help_at = usb_devices();
  if (!_help_at.empty() && _help_at == _help_none) {
    _help_next = now + 1;
    return;
  }
  _help_stop = false;
  _helper = std::async(std::launch::async, [this, on = _on_port, leave = _help_usb2]() mutable {
    leave.push_back(on);
    Look look;
    for (const Plugged &p : usb3_8812bus(leave, _help_stop))
      if (!p.usb3 && p.can_open)
        look.stayed.push_back(p.place());
    look.there = plugged_digital(true);
    leave.pop_back();
    for (const std::string &at : leave)
      if (std::any_of(look.there.begin(), look.there.end(), [&](const Plugged &p) { return p.place() == at; }))
        look.stayed.push_back(at);
    return look;
  });
}

void LinkProcess::ended(const std::string &why) {
  _scan.running = false, _scan_seq = 0;
  _said = busy() && _want.camera == _runs.camera ? "The link was started again: look here whether the camera took it" : ""; // (and not of the camera before)
  _ask = {};
  if (_asked)
    return; // (started again at once)
  _next = steady_s() + 2; // by itself: again, in a moment
  _problem = why;
  std::fprintf(stderr, "now_link: %s\n", why.c_str());
}

void LinkProcess::found(const std::vector<Plugged> &there) {
  _there = there;
  std::sort(_there.begin(), _there.end(), [](const Plugged &p, const Plugged &q) { return p.place() < q.place(); }); // (in the menu each stays where it was)
}

void LinkProcess::start(const std::vector<Plugged> &there) {
  _looked = true, found(there);
  _help_none.clear(), _help_next = _help_wait = 0; // (another one may be the link's now)
  std::error_code ec;
  const std::string program = (std::filesystem::read_symlink("/proc/self/exe", ec).parent_path() / "now_link").string();
  // The card, where it is chosen: another where it cannot be had, or its link ended soon after its start
  Card *card = _want.card && (there.empty() || (_want.tx_port == kCardPlace && steady_s() >= _card_from && _want.card->can_link())) ? _want.card : nullptr;
  const Plugged *a = card ? nullptr : link_adapter(there, _want.tx_port);
  _on_port = card ? kCardPlace : a ? a->place() : "";
  if ((!a && !card) || access(program.c_str(), X_OK) != 0) {
    _problem = a || card              ? program + " is missing"
               : !_camera_only.empty() ? "An " + _camera_only + " is for the camera only: plug in another adapter"
               : there.empty()        ? "No adapter found: plug one in"
                                      : "The adapter cannot be opened";
    _next = steady_s() + 1;
    return;
  }
  if (card && steady_s() < _card_from) { // (_problem says why)
    _next = steady_s() + 1;
    return;
  }
  const auto second = std::find_if(there.begin(), there.end(), [&](const Plugged &p) { return p.can_open && &p != a; });
  const std::string adapter = card ? card->link_adapter() : usb_spec(*a), ear = _want.adapters > 1 && second != there.end() ? usb_spec(*second) : "";
  const std::string state = card ? config_dir() + "/card" : _dir; // (root's files, there)
  for (const char *left : {"/channel", "/width"}) // (what a move left: it would go before --channel and --width)
    std::filesystem::remove(state + left, ec);
  char id[8];
  std::snprintf(id, sizeof id, "%04x", _want.camera);
  std::vector<std::string> args{program, "--adapter", adapter, "--role", "1", "--link-id", id, "--channel", std::to_string(_want.channel), "--width", std::to_string(_want.width),
                                "--state", state, "--video-out", _video, "--live-out", _live_name, "--http-local", "--http-port", std::to_string(_port = free_port())};
  const now::KnownAdapter *known = a ? now::known_adapter(a->vid, a->pid) : nullptr;
  if (const int km = known ? std::min(kRangeKm, now::range_km_max(*known)) : kRangeKm; km > 0) // (one that cannot wait longer: refused with it)
    args.insert(args.end(), {"--range-km", std::to_string(km)});
  if (!ear.empty())
    args.insert(args.end(), {"--ear", ear});
  if (_want.tx_qdb != 0)
    args.insert(args.end(), {"--txpwr-qdb", std::to_string(_want.tx_qdb)});
  if (has_link_key())
    args.insert(args.end(), {"--psk", key_file()});
  if (!_want.retransmit)
    args.push_back("--mute");
  const auto started = [&](const std::string &on) {
    _runs = _want, _asked = false, _started = steady_s();
    _problem.clear();
    std::fprintf(stderr, "now_link: %s%s%s, camera %s on channel %d%s, %s\n", on.c_str(), ear.empty() ? "" : ", helped by ", ear.c_str(), id, _want.channel, _want.width == 10 ? " at 10 MHz" : "",
                 _want.retransmit ? "retransmission on (transmits)" : "receives only");
  };
  if (card) {
    if (card->link(args))
      _on = card, started(adapter);
    else
      _problem = card->name + ": " + card->words(), _next = steady_s() + 0.5; // (it is on its way back from another job, or cannot)
    return;
  }
  std::vector<char *> argv;
  for (std::string &s : args)
    argv.push_back(s.data());
  argv.push_back(nullptr);
  const int in = open("/dev/null", O_RDONLY | O_CLOEXEC);
  const int out = open((_dir + "/now_link.log").c_str(), O_WRONLY | O_CREAT | O_CLOEXEC | (_first ? O_TRUNC : O_APPEND), 0600);
  const int err = open((_dir + "/now_link.err").c_str(), O_WRONLY | O_CREAT | O_CLOEXEC | O_TRUNC, 0600);
  sigset_t all, was; // (a SIGTERM before the child has its own handling would only set a flag of this program's, and be lost)
  sigfillset(&all), pthread_sigmask(SIG_SETMASK, &all, &was);
  const pid_t me = getpid();
  const pid_t pid = fork();
  if (pid == 0) { // (only what is safe after a fork of many threads)
    signal(SIGTERM, SIG_DFL);         // (not this program's handler: one that comes before the exec must end it too)
    pthread_sigmask(SIG_SETMASK, &was, nullptr);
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
  pthread_sigmask(SIG_SETMASK, &was, nullptr);
  for (const int fd : {in, out, err})
    if (fd >= 0)
      close(fd);
  if (pid < 0) {
    _problem = "The link could not be started", _next = steady_s() + 1;
    return;
  }
  _pid = pid, _first = false, started(adapter + " at USB " + (a->usb3 ? "3" : "2"));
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
  const auto number = [&](const char *k) { return j.contains(k) && j[k].is_number_integer() ? j[k].get<int>() : 0; };
  l.channel = number("ch"), l.commands = number("cj") == 1;
  l.moving_to = text("jp").empty() || text("jp") == "idle" ? 0 : number("jc");
  l.width = number("width") == 10 ? 10 : 20;
  if (const auto w = j.find("widths"); w != j.end() && w->is_array())
    l.has_10 = std::find(w->begin(), w->end(), 10) != w->end();
  if (const auto w = j.find("width_change"); w != j.end() && w->is_object())
    l.width_failed = w->value("state", "") == "reverted" || w->value("state", "") == "refused" ? w->value("n", 1) : 0;
  l.quality = j.contains("auto60") ? "auto60" : j.contains("auto") ? "auto" : number("cap") > 0 ? std::to_string(number("cap")) : "";
  if (const auto s = j.find("set"); s != j.end() && s->is_object())
    for (const auto &[k, v] : s->items())
      if (v.is_string())
        l.settings[k] = v.get<std::string>();
  l.second = j.contains("ea") && j["ea"] == 1;
  l.key = text("km") == "unknown" ? "" : text("km");
  l.other_ground = text("view_only_why") == "other_ground" && steady_s() > _started + 10; // (before: it can mean our own last run)
  if (const auto r = j.find("per_s"); r != j.end() && r->is_object()) {
    const auto figure = [&](const char *k) -> std::optional<double> {
      const auto v = r->find(k);
      return v != r->end() && v->is_number() ? std::optional(v->get<double>()) : std::nullopt;
    };
    l.received = figure("received"), l.lost = figure("lost_pct"), l.repaired = figure("fec_pct"), l.rssi = figure("rssi_dbm");
  }
  if (j.contains("blind") && j["blind"] == true)
    _one_way_at = steady_s();
  l.one_way = l.received.value_or(0) > 0 && steady_s() < _one_way_at + 3; // (held: it comes and goes where the link just fails)
  _live = l, _live_at = steady_s();
}

LinkProcess::Live LinkProcess::live() const { return steady_s() - _live_at < 0.5 ? _live : Live{}; }

} // namespace fpv
