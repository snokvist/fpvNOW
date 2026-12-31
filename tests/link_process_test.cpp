// SPDX-License-Identifier: GPL-2.0-only
// The digital link's child (src/link_process.cpp) and its second adapter: one that is unplugged and comes back, comes at USB 2,
// comes later, or cannot be used, while the link runs. The adapters are made up here, and so is now_link: this program again,
// under that name in a folder of its own.
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

#include "../src/card.h"
#include "../src/decode.h"
#include "../src/h265.h"
#include "../src/link_process.h"

namespace fs = std::filesystem;

// now_link: says twenty times a second whether its second adapter runs, and takes POST /ear. What it was started with and asked
// goes to the file `asked`; files from the test: `gone` takes the second adapter away, `refuses` lets none be opened, `no` has the
// request itself refused, `slow` makes the start take 2 s, `dies` ends it at once, `10` lets the
// adapter do 10 MHz, `trial` has a change to that under way, `kept` has it done, `back` has it failed
int now_link(int argc, char **argv, const fs::path &dir) {
  std::string live, port, ear, state, all = "start";
  for (int i = 1; i + 1 < argc; i++) {
    const std::string a = argv[i];
    if (a == "--live-out")
      live = argv[i + 1];
    if (a == "--http-port")
      port = argv[i + 1];
    if (a == "--ear")
      ear = argv[i + 1], all += " " + ear;
    if (a == "--state") // (the width there would go before --width)
      state = argv[i + 1], all += fs::exists(fs::path(state) / "width") ? " leftover" : "";
    if (a == "--width" && std::string(argv[i + 1]) == "10")
      all += " at 10 MHz";
  }
  const auto log = [&](const std::string &s) { std::ofstream(dir / "asked", std::ios::app) << s << std::endl; };
  log(all);
  if (fs::exists(dir / "slow"))
    usleep(2000000);
  if (fs::exists(dir / "dies"))
    return std::fputs("the adapter does not answer\ndevourer [W] not applied: tx.be_fast_retry\n", stderr), 2;
  const int out = socket(AF_UNIX, SOCK_DGRAM, 0), web = socket(AF_INET, SOCK_STREAM, 0), one = 1;
  sockaddr_un u{};
  u.sun_family = AF_UNIX, std::memcpy(u.sun_path + 1, live.data() + 1, live.size() - 1);
  sockaddr_in in{};
  in.sin_family = AF_INET, in.sin_port = htons(static_cast<uint16_t>(std::stoi(port))), in.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  setsockopt(web, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
  if (bind(web, reinterpret_cast<sockaddr *>(&in), sizeof in) != 0 || listen(web, 4) != 0)
    return 1;
  int opening = 0;
  while (true) {
    if (fs::remove(dir / "gone"))
      ear.clear();
    if (opening > 0 && --opening == 0 && fs::exists(dir / "refuses"))
      ear.clear();
    if (fs::exists(dir / "kept"))
      std::ofstream(fs::path(state) / "width") << 10;
    const std::string s = "{\"up\":true,\"ch\":60,\"ea\":" + std::string(ear.empty() || opening > 0 ? "0" : "1") +
                          (fs::exists(dir / "trial") ? ",\"jp\":\"trial\",\"jc\":60" : ",\"jp\":\"idle\",\"jc\":0") +
                          (fs::exists(dir / "trial") || fs::exists(dir / "kept") ? ",\"width\":10" : ",\"width\":20") +
                          (fs::exists(dir / "back") ? ",\"width_change\":{\"n\":2,\"state\":\"reverted\",\"cap\":1500}" : "") +
                          (fs::exists(dir / "heard") ? ",\"per_s\":{\"received\":800}" : "") +
                          (fs::exists(dir / "10") ? ",\"widths\":[20,10]}" : ",\"widths\":[20]}");
    sendto(out, s.data(), s.size(), 0, reinterpret_cast<sockaddr *>(&u), static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + live.size()));
    pollfd p{web, POLLIN, 0};
    if (poll(&p, 1, 50) <= 0)
      continue;
    const int c = accept(web, nullptr, nullptr);
    char b[1024]{};
    if (recv(c, b, sizeof b - 1, 0) > 0) {
      const std::string r(b), k = "POST /ear?adapter=";
      const bool ok = r.rfind(k, 0) == 0 && ear.empty() && r.find("X-Waybeam: 1") != std::string::npos;
      if (ok && fs::exists(dir / "no"))
        log("no " + r.substr(k.size(), r.find(' ', k.size()) - k.size()));
      else if (ok)
        ear = r.substr(k.size(), r.find(' ', k.size()) - k.size()), opening = 4, log("ear " + ear);
      const bool scan = r.rfind("GET /scan", 0) == 0;
      const std::string a = r.rfind("POST /scan", 0) == 0 ? "HTTP/1.1 202 Accepted\r\n\r\nscanning\n"
                            : scan ? "HTTP/1.1 200 OK\r\n\r\n{\"state\":\"done\",\"seq\":1,\"n\":50,\"hits\":[{\"ch\":60,\"width\":10,\"id\":\"5743\",\"rssi\":-50,\"km\":\"none\",\"view_only_why\":\"\"}]}"
                            : ok && !fs::exists(dir / "no") ? "HTTP/1.1 202 Accepted\r\n\r\nopening\n" : "HTTP/1.1 409 Conflict\r\n\r\nno\n";
      send(c, a.data(), a.size(), MSG_NOSIGNAL);
    }
    close(c);
  }
}

namespace {

std::mutex g_m;
std::vector<fpv::Plugged> g_there;
std::string g_camera_only; // the model of an adapter for the camera only that is plugged in too
int g_switches = 0; // how often one was switched to USB 3 ...
bool g_usb3 = true; // ... which goes well: on bus + 1
int g_looks = 0;
int g_fail = 0;
const char *g_case = "";
void check(bool ok, const char *what, int line) {
  if (!ok)
    std::printf("FAIL %s, line %d: %s\n", g_case, line, what), g_fail++;
}
#define CHECK(c) check(c, #c, __LINE__)

fpv::Plugged at(int bus, bool usb3 = true, bool can_open = true) { return {bus, 1, 0x0bda, 0xb812, "1", usb3, can_open, "RTL8812BU"}; }
void there(std::vector<fpv::Plugged> v) {
  const std::lock_guard g(g_m);
  g_there = std::move(v);
}

} // namespace

namespace fpv {
double steady_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
int bind_datagrams(const std::string &name) {
  const int s = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
  sockaddr_un u{};
  u.sun_family = AF_UNIX, std::memcpy(u.sun_path + 1, name.data() + 1, name.size() - 1);
  return bind(s, reinterpret_cast<sockaddr *>(&u), static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + name.size())) == 0 ? s : -1;
}
std::string usb_devices() {
  const std::lock_guard g(g_m);
  std::string s = "x";
  for (const Plugged &p : g_there)
    s += p.place();
  return s;
}
std::vector<Plugged> plugged_digital(bool) {
  const std::lock_guard g(g_m);
  return g_looks++, g_there;
}
std::string plugged_camera_only() {
  const std::lock_guard g(g_m);
  return g_camera_only;
}
std::vector<Plugged> usb3_8812bus(const std::vector<std::string> &in_use, const std::atomic<bool> &) {
  const std::lock_guard g(g_m);
  for (Plugged &p : g_there)
    if (!p.usb3 && p.can_open && std::count(in_use.begin(), in_use.end(), p.place()) == 0) {
      g_switches++;
      if (g_usb3)
        p.usb3 = true, p.bus++;
    }
  return g_there;
}
const Plugged *link_adapter(const std::vector<Plugged> &v, const std::string &) { return v.empty() ? nullptr : &v[0]; }
const Plugged *helper_adapter(const std::vector<Plugged> &v, const std::string &link) {
  const Plugged *best = nullptr;
  for (const Plugged &p : v)
    if (p.can_open && p.place() != link && (!best || (p.usb3 && !best->usb3)))
      best = &p;
  return best;
}
} // namespace fpv

namespace {

fs::path g_dir;
std::string asked() { // (its lines)
  std::ifstream f(g_dir / "asked");
  return {std::istreambuf_iterator<char>(f), {}};
}
int count(const std::string &s, const std::string &what) {
  int n = 0;
  for (size_t i = 0; (i = s.find(what, i)) != std::string::npos; i += what.size())
    n++;
  return n;
}

// A card of the computer's that carries the link
struct Card : fpv::Card {
  pid_t pid = -1;
  Card() : fpv::Card("Card", "C", "") {}
  ~Card() override { want(false); }
  bool on() const override { return pid > 0; }
  std::unique_ptr<fpv::Adapter> open(int, double, const kp::PictureOpts &, fpv::Picture &) override { std::abort(); }
  void want(bool on) override {
    if (!on && pid > 0)
      kill(pid, SIGKILL), waitpid(pid, nullptr, 0), pid = -1;
  }
  bool settle() override { return false; }
  std::string link_adapter() const override { return "pci:0000:03:00.0"; }
  bool link(const std::vector<std::string> &a) override {
    std::vector<char *> v;
    for (const std::string &x : a)
      v.push_back(const_cast<char *>(x.c_str()));
    v.push_back(nullptr);
    if ((pid = fork()) == 0)
      execv(v[0], v.data()), _exit(127);
    return true;
  }
  bool can_link() const override { return true; }
  bool linking() const override { return pid > 0; }
  std::string words() const override { return ""; }
};

fpv::LinkProcess::Config config(int adapters) {
  fpv::LinkProcess::Config c;
  c.camera = 0x5743, c.channel = 60, c.retransmit = false, c.adapters = adapters;
  return c;
}

// The link with these adapters; look(seconds) each 10 ms until it is true, or 14 s
double run(const char *name, std::vector<fpv::Plugged> v, const fpv::LinkProcess::Config &c, const std::function<bool(double, fpv::LinkProcess &)> &look) {
  g_case = name;
  for (const char *f : {"asked", "gone", "refuses", "no", "slow", "dies", "10", "trial", "kept", "back", "heard"})
    fs::remove(g_dir / f);
  there(std::move(v)), g_switches = 0, g_usb3 = true;
  double t = 0;
  bool done = false;
  const double t0 = fpv::steady_s();
  {
    fpv::LinkProcess link(c, "@video");
    while (!done && (t = fpv::steady_s() - t0) < 14)
      link.tick(true, true), done = look(t, link), usleep(10000);
  }
  CHECK(done);
  std::printf("%s: %.1f s\n", name, t);
  return t;
}
void gone() { std::ofstream(g_dir / "gone"); }

constexpr int kCases = 14;
void file(const char *name) { std::ofstream(g_dir / name); }
void one(int n) {
  int step = 0;
  double at_s = 0;
  if (n == 0) {
    // Away for a second, and back: told to use it once, and the link is the same one all the time
    run("back", {at(2), at(8)}, config(2), [&](double t, fpv::LinkProcess &l) {
      if (step == 0 && l.live().second)
        there({at(2)}), gone(), step = 1;
      else if (step == 1 && l.live().known && !l.live().second)
        at_s = t, step = 2;
      else if (step == 2 && t > at_s + 1)
        CHECK(asked().find("ear") == std::string::npos && l.adapters().size() == 2), there({at(2), at(8)}), at_s = t, step = 3;
      else if (step == 3 && l.live().second)
        CHECK(t < at_s + 3.5), step = 4, at_s = t;
      return step == 4 && t > at_s + 2.5;
    });
    CHECK(asked() == "start 0bda:b812@8-1\near 0bda:b812@8-1\n");
  } else if (n == 1) {
    // Plugged in later, at USB 2: switched, then used, and in the list
    run("later, at USB 2", {at(2)}, config(2), [&](double t, fpv::LinkProcess &l) {
      if (step == 0 && l.live().known && t > 0.5)
        there({at(2), at(7, false)}), step = 1;
      return step == 1 && l.live().second && l.adapters().size() == 2;
    });
    CHECK(asked() == "start\near 0bda:b812@8-1\n" && g_switches == 1);
  } else if (n == 2) {
    // It stays at USB 2 (its port or cable), and does not open: used as it is, not switched again; tried less and less often
    run("stays at USB 2, does not open", {at(2)}, config(2), [&](double t, fpv::LinkProcess &l) {
      if (step == 0 && l.live().known)
        g_usb3 = false, file("refuses"), there({at(2), at(7, false)}), step = 1;
      return t > 13;
    });
    CHECK(count(asked(), "ear 0bda:b812@7-1\n") == 2 && count(asked(), "start") == 1 && g_switches == 1);
  } else if (n == 3) {
    // The second one is for something else (ExpressLRS): not looked for
    int looks = 0;
    run("one only", {at(2), at(8)}, config(1), [&](double t, fpv::LinkProcess &) {
      const std::lock_guard g(g_m);
      if (t < 1)
        looks = g_looks;
      return t > 4;
    });
    CHECK(asked() == "start\n" && looks == g_looks);
  } else if (n == 4) {
    // No other adapter: looked for once, then only when something is plugged in
    int looks = 0;
    run("none there", {at(2)}, config(2), [&](double t, fpv::LinkProcess &) {
      const std::lock_guard g(g_m);
      looks = g_looks;
      return t > 5;
    });
    CHECK(asked() == "start\n" && looks == 2); // (the start's, and this one)
  } else if (n == 5) {
    // now_link does not take it: asked less and less often too
    run("not taken", {at(2)}, config(2), [&](double t, fpv::LinkProcess &l) {
      if (step == 0 && l.live().known)
        file("no"), there({at(2), at(8)}), step = 1;
      return t > 13;
    });
    CHECK(count(asked(), "no 0bda:b812@8-1\n") == 2);
  } else if (n == 6) {
    // One at USB 3 that does not open, and another on a USB 2 port: that one is switched once, not at each look
    run("another at USB 2", {at(2)}, config(2), [&](double t, fpv::LinkProcess &l) {
      if (step == 0 && l.live().known)
        g_usb3 = false, file("refuses"), there({at(2), at(8), at(7, false)}), step = 1;
      return t > 13;
    });
    CHECK(count(asked(), "ear 0bda:b812@8-1\n") == 2 && g_switches == 1);
  } else if (n == 7) {
    // The second one's job is changed to Video, while it is at USB 2: what the link before said last starts no look (which
    // would switch it while the new one opens it)
    run("Off, then Video", {at(2), at(7, false)}, config(1), [&](double t, fpv::LinkProcess &l) {
      if (step == 0 && l.live().known && t > 1)
        g_switches = 0, g_looks = 0, file("slow"), l.set(config(2)), step = 1, at_s = t;
      if (step == 1 && t > at_s + 1.5)
        CHECK(g_looks == 1), step = 2; // (the start's)
      return step == 2 && l.live().second;
    });
  } else if (n == 8) {
    // Alone on USB, then the card's helper: it is looked for again when it fails there, though nothing was unplugged
    Card card;
    fpv::LinkProcess::Config c = config(2);
    c.card = &card;
    run("the card's", {at(2)}, c, [&](double t, fpv::LinkProcess &l) {
      if (step == 0 && t > 2.5)
        c.tx_port = fpv::kCardPlace, l.set(c), step = 1;
      else if (step == 1 && l.on_card() && l.live().second)
        gone(), step = 2, at_s = t;
      else if (step == 2 && l.live().known && !l.live().second)
        step = 3;
      return step == 3 && l.live().second;
    });
  } else if (n == 9) {
    // Not to be opened yet
    run("not to be opened yet", {at(2), at(8, true, false)}, config(2), [&](double t, fpv::LinkProcess &l) {
      if (t > 3)
        there({at(2), at(8)});
      return t > 3 && l.live().second;
    });
  } else if (n == 13) {
    // The channel's width: followed once a change is kept, not on its trial, and the link goes on; a scan says each camera's
    run("a change of width", {at(2)}, config(1), [&](double, fpv::LinkProcess &l) {
      if (step == 0 && l.live().known)
        file("10"), file("trial"), step = 1;
      else if (step == 1 && l.live().width == 10) // (it does not hold)
        CHECK(l.live().moving_to == 60 && l.width() == 20 && l.live().width_failed == 0), file("back"), fs::remove(g_dir / "trial"), step = 2;
      else if (step == 2 && l.live().width_failed == 2)
        CHECK(l.live().moving_to == 0 && l.width() == 20), fs::remove(g_dir / "back"), file("kept"), step = 3;
      else if (step == 3 && l.width() == 10)
        l.scan(), step = 4;
      else if (step == 4 && l.scanned().done)
        CHECK(l.scanned().found.size() == 1 && l.scanned().found[0].width == 10), fs::remove(g_dir / "kept"), step = 5; // (and back to 20)
      return step == 5 && l.width() == 20 && l.scanned().found[0].width == 20;
    });
    CHECK(asked() == "start\n");
    // ... an adapter without 10 MHz: started all the same, and the camera's width is not forgotten
    fpv::LinkProcess::Config c = config(1);
    c.width = 10;
    run("no 10 MHz", {at(2)}, c, [&](double t, fpv::LinkProcess &l) { return CHECK(l.width() == 10), t > 1 && l.live().known && !l.live().has_10; });
    CHECK(asked() == "start at 10 MHz\n");
    // ... which hears it all the same: it is at 20
    run("no 10 MHz, but heard", {at(2)}, c, [&](double t, fpv::LinkProcess &l) { return t > 0.5 ? file("heard") : void(), l.width() == 20; });
  } else if (n == 11) {
    // Why it ended: its last words, but for devourer's warnings, which are about something else
    file("dies");
    g_case = "says why", there({at(2)});
    fpv::LinkProcess link(config(1), "@video");
    for (const double end = fpv::steady_s() + 5; link.problem().empty() && fpv::steady_s() < end; usleep(10000))
      link.tick(true, true);
    CHECK(link.problem() == "The link ended: the adapter does not answer");
    // ... and why it does not begin
    there({});
    for (const char *camera : {"", "RTL8733BU"}) {
      g_camera_only = camera;
      fpv::LinkProcess none(config(1), "@video2");
      for (const double end = fpv::steady_s() + 5; none.problem().empty() && fpv::steady_s() < end; usleep(10000))
        none.tick(true, true);
      CHECK(none.problem() == (*camera ? "An RTL8733BU is for the camera only: plug in another adapter" : "No adapter found: plug one in"));
    }
    CHECK(fpv::says_why("devourer [E] gone") && !fpv::says_why("devourer [I] up") && !fpv::says_why(""));
  } else if (n == 10) {
    // Let go for another mode: not over before the card is back, and none of the window's turns waits for it
    struct Slow : Card {
      double back = 0; // (when it is with Wi-Fi again)
      void want(bool on) override {
        if (!on && linking() && back == 0)
          back = fpv::steady_s() + 2;
      }
      bool linking() const override { return pid > 0 && (back == 0 || fpv::steady_s() < back); }
      ~Slow() override { Card::want(false); }
    } card;
    fpv::LinkProcess::Config c = config(1);
    c.card = &card, c.tx_port = fpv::kCardPlace;
    double longest = 0, took = 0;
    run("let go", {}, c, [&](double, fpv::LinkProcess &l) {
      if (!l.live().known)
        return false;
      const double t0 = fpv::steady_s();
      for (bool over = false; !over && took < 5;) { // (the window's turns meanwhile)
        const double t1 = fpv::steady_s();
        over = l.let_go();
        longest = std::max(longest, fpv::steady_s() - t1), took = fpv::steady_s() - t0;
        usleep(10000);
      }
      return true;
    });
    CHECK(took >= 2 && took < 2.2);
    CHECK(longest < 0.1);
  } else {
    // Left at the very moment it is started: it ends at once, it does not go on (and transmit) until it is ended by force
    g_case = "left as it starts", there({at(2)});
    signal(SIGTERM, [](int) {}); // (as fpvNOW has one)
    const std::vector<char> large(200 << 20, 1); // (its size: the fork takes a while)
    int started = 0;
    double longest = 0;
    for (int k = 0; k < 12; k++) {
      double t = 0;
      {
        fpv::LinkProcess link(config(1), "@video");
        siginfo_t i;
        const double end = fpv::steady_s() + 3;
        while (waitid(P_ALL, 0, &i, WEXITED | WNOHANG | WNOWAIT) != 0 && fpv::steady_s() < end) // (until there is a child)
          link.tick(true, true);
        started += waitid(P_ALL, 0, &i, WEXITED | WNOHANG | WNOWAIT) == 0;
        t = fpv::steady_s();
      }
      longest = std::max(longest, fpv::steady_s() - t);
    }
    std::printf("%s: %d times, the longest end %.2f s\n", g_case, started, longest);
    CHECK(started == 12 && longest < 1 && large[1]);
  }
}

} // namespace

int main(int argc, char **argv) {
  const fs::path self = fs::read_symlink("/proc/self/exe"), dir = self.parent_path();
  if (self.filename() == "now_link")
    return now_link(argc, argv, dir);
  if (argc == 2) { // (the copy)
    g_dir = dir;
    one(std::atoi(argv[1]));
    return g_fail > 0;
  }
  std::vector<std::pair<pid_t, fs::path>> runs; // (all at once, each in a folder of its own)
  for (int i = 0; i < kCases; i++) {
    char tmp[] = "/tmp/link_process_test.XXXXXX";
    if (!mkdtemp(tmp))
      return 1;
    const fs::path d = tmp;
    fs::copy_file(self, d / "test"), fs::copy_file(self, d / "now_link");
    const pid_t p = fork();
    if (p == 0) {
      setenv("XDG_CONFIG_HOME", tmp, 1);
      execl((d / "test").c_str(), "test", std::to_string(i).c_str(), nullptr);
      _exit(127);
    }
    runs.push_back({p, d});
  }
  int failed = 0;
  for (const auto &[p, d] : runs) {
    int status = 1;
    waitpid(p, &status, 0);
    failed += status != 0;
    fs::remove_all(d);
  }
  std::printf("%d of %d cases failed\n", failed, kCases);
  return failed > 0;
}
