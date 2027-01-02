// SPDX-License-Identifier: GPL-2.0-only
// The analog viewer (src/analog.cpp) with 8812BUs that are not there: libusb's list, the receiver, the window, sound and the
// recorder are made up here. Two on one USB bus are both opened; one that does not open takes nothing from the other, and
// joins it once it can be opened; one that was unplugged comes back. And the MT7921AU as one of them.
#include <dirent.h>
#include <dlfcn.h>
#include <libusb.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "../src/analog.h"
#include "../src/elrs_view.h"
#include "../src/card.h"
#include "../src/decode.h"
#include "../src/elrs_listener.h"
#include "../src/recorder.h"
#include "../sim/transmitter.h"
#include "../src/pci_feed.h"
#include "aic8800.h" // (Receiver has one: its constructor here wants to know what it is)
#include "mt_card.h" // (likewise)
#include "mt_chip.h"
#include "../src/sound.h"
#include "../src/stick_nav.h"
#include "../src/usb_adapters.h"
#include "session.h"
#include "usbmode.h"

namespace {

int g_fail = 0;
#define CHECK(c)                                                            \
  do {                                                                      \
    if (!(c)) {                                                             \
      std::printf("FAIL %s, %s:%d: %s\n", g_case, __FILE__, __LINE__, #c);  \
      g_fail++;                                                             \
    }                                                                       \
  } while (0)
const char *g_case = "";

// The adapters plugged in, in libusb's order; who has each: a Receiver, or another program (g_others)
struct Dev {
  uint8_t bus, port;
  bool mt = false, cu = false; // an MT7921AU, an 8812CU; else an 8812BU
  std::string place() const { return std::to_string(bus) + "-" + std::to_string(port); }
};
std::mutex g_m;
std::vector<Dev> g_devs;
std::map<std::string, const void *> g_held;
std::set<std::string> g_others, g_shut; // (g_shut: there, and not to be opened: no access rule)
std::map<std::string, int> g_opens; // how often each was opened
int g_late = 0;                     // the port of one that comes back at USB 2 just after another was switched; -1: those in g_shut can be opened then
std::set<const void *> g_streams;   // receivers that run
uint64_t g_drops = 0;               // the banks they say they dropped, since they were opened
std::set<const void *> g_cards;     // receivers that have the card open
wsdr::BankSink g_sink;              // the last one's that was started
wsdr::RxSettings g_rs;              // ... and what a receiver was last set to
std::atomic<uint32_t> g_cfg{0};     // ... how often
bool g_hung = false, g_card_shut = false, g_dead = false; // its stream has given up; it cannot be opened; it hangs: gives up each time, slow to close
bool g_slow = false;               // an 8812CU takes a second to close
int g_closes = 0;                  // how often that was begun
std::set<const void *> g_lost;      // ... whose adapter went away: until they are opened again

} // namespace

extern "C" {
int libusb_init(libusb_context **c) { return *c = nullptr, 0; }
void libusb_exit(libusb_context *) {}
ssize_t libusb_get_device_list(libusb_context *, libusb_device ***l) {
  const std::lock_guard g(g_m);
  auto **v = new libusb_device *[g_devs.size() + 1]();
  for (size_t i = 0; i < g_devs.size(); i++)
    v[i] = reinterpret_cast<libusb_device *>(new Dev(g_devs[i]));
  return *l = v, static_cast<ssize_t>(g_devs.size());
}
void libusb_free_device_list(libusb_device **l, int) {
  for (auto **p = l; *p; p++)
    delete reinterpret_cast<Dev *>(*p);
  delete[] l;
}
int libusb_get_device_descriptor(libusb_device *dev, libusb_device_descriptor *d) {
  std::memset(d, 0, sizeof *d);
  if (reinterpret_cast<Dev *>(dev)->mt)
    return d->idVendor = 0x0e8d, d->idProduct = 0x7961, 0;
  return d->idVendor = 0x0bda, d->idProduct = reinterpret_cast<Dev *>(dev)->cu ? 0xc812 : 0xb812, 0;
}
uint8_t libusb_get_bus_number(libusb_device *d) { return reinterpret_cast<Dev *>(d)->bus; }
uint8_t libusb_get_device_address(libusb_device *d) { return reinterpret_cast<Dev *>(d)->port; }
int libusb_get_port_numbers(libusb_device *d, uint8_t *p, int) { return p[0] = reinterpret_cast<Dev *>(d)->port, 1; }
int libusb_get_device_speed(libusb_device *d) { return reinterpret_cast<Dev *>(d)->bus == 1 ? LIBUSB_SPEED_HIGH : LIBUSB_SPEED_SUPER; }
int libusb_open(libusb_device *d, libusb_device_handle **h) {
  const std::lock_guard g(g_m);
  if (g_shut.count(reinterpret_cast<Dev *>(d)->place()))
    return *h = nullptr, LIBUSB_ERROR_ACCESS;
  return *h = reinterpret_cast<libusb_device_handle *>(d), 0;
}
void libusb_close(libusb_device_handle *) {}
// What is on USB for usb_devices(): a folder of ours, with a file more for each change (usb_changed)
std::string g_usb;
DIR *opendir(const char *path) {
  static const auto real = reinterpret_cast<DIR *(*)(const char *)>(dlsym(RTLD_NEXT, "opendir"));
  return real(!g_usb.empty() && std::strcmp(path, "/sys/bus/usb/devices") == 0 ? g_usb.c_str() : path);
}
}
void usb_changed() {
  static int n = 0;
  std::ofstream(g_usb + "/" + std::to_string(n++));
}

// The receiver: it opens the first adapter on the bus (and the port, where one is given), as Session::open does
namespace wsdr {
Receiver::Receiver(Logger_t log) : _log(std::move(log)) {}
Receiver::~Receiver() { close(); }
void Receiver::open(uint16_t pid, const RxSettings &rs, int bus, const std::string &port, int) {
  close();
  const std::lock_guard g(g_m);
  g_rs = rs;
  if (mt_pid(pid) && bus < 0) { // the card: one reader at a time
    if (g_card_shut || !g_cards.empty())
      throw OpenError(OpenError::Busy, "it is busy");
    g_cards.insert(this), g_opens["card"]++, g_hung = g_dead;
    _open = true, _set = rs, _st = {}, _caps = {}, _caps.pid = pid, _caps.min_rate_sel = 1, _caps.paths = 2, _caps.gain_max = 60, _caps.chip = "MT7922";
    return;
  }
  for (const Dev &d : g_devs) {
    if ((bus >= 0 && d.bus != bus) || (!port.empty() && std::to_string(d.port) != port) || d.mt != mt_pid(pid))
      continue;
    if (g_shut.count(d.place()))
      throw OpenError(OpenError::Permission, "permission denied");
    if (g_held.count(d.place()) || g_others.count(d.place()))
      throw OpenError(OpenError::Busy, "claim failed (adapter busy?)");
    g_held[d.place()] = this, g_opens[d.place()]++, g_lost.erase(this), g_drops = 0;
    _open = true, _set = rs, _st = {}, _caps = {};
    _caps.pid = pid, _caps.superspeed = true, _caps.min_rate_sel = 1, _caps.paths = 2, _caps.gain_max = 49, _caps.chip = d.mt ? "MT7921" : "RTL8822B";
    if (d.mt) // (it has no MAC to tell)
      return;
    _caps.cu = pid == kPid8812cu;
    _caps.mac = "00:00:00:00:0" + std::to_string(d.bus) + ":0" + std::to_string(d.port);
    return;
  }
  throw OpenError(OpenError::NotFound, "adapter not found");
}
void Receiver::close() {
  if (std::unique_lock g(g_m); g_dead && g_cards.count(this))
    g_closes++, g.unlock(), usleep(1500000);
  if (g_slow && _open && _caps.cu)
    sleep(1);
  const std::lock_guard g(g_m);
  std::erase_if(g_held, [this](const auto &h) { return h.second == this; });
  g_streams.erase(this), g_cards.erase(this), _open = false;
}
void Receiver::start(BankSink to) {
  const std::lock_guard g(g_m);
  g_sink = std::move(to);
  g_streams.insert(this);
}
void Receiver::stop() {
  const std::lock_guard g(g_m);
  g_streams.erase(this);
}
void Receiver::set(const RxSettings &s) {
  const std::lock_guard g(g_m);
  _set = g_rs = s, g_cfg++;
}
int Receiver::igi_for(double, bool) { return 0; }
RxStatus Receiver::status() const {
  const std::lock_guard g(g_m);
  RxStatus s;
  s.drops = g_drops;
  if (!g_streams.count(this))
    return s;
  if (g_cards.count(this)) {
    s.state = g_hung ? RxState::Error : RxState::Streaming, s.gave_up = g_hung ? RxGaveUp::StreamFailing : RxGaveUp::None, s.banks = !g_dead;
    return s;
  }
  if (std::none_of(g_devs.begin(), g_devs.end(), [this](const Dev &d) {
        const auto h = g_held.find(d.place());
        return h != g_held.end() && h->second == this;
      }))
    g_lost.insert(this);
  s.state = g_lost.count(this) ? RxState::Lost : RxState::Streaming;
  return s;
}
} // namespace wsdr

// Bus 1 is the USB 2 side of bus 2's ports: switched, an adapter is there a second later
namespace wsdr {
const char *usb3_switch_name(Usb3Switch) { return "requested"; }
Usb3Switch request_usb3(uint16_t, int bus, const std::string &port, std::string *, bool) {
  const std::lock_guard g(g_m);
  if (g_shut.count(std::to_string(bus) + "-" + port))
    return Usb3Switch::Failed;
  std::erase_if(g_devs, [&](const Dev &d) { return d.bus == bus && std::to_string(d.port) == port; });
  std::thread([port, late = std::exchange(g_late, 0)] {
    usleep(100000);
    if (late > 0) {
      const std::lock_guard g(g_m);
      g_devs.push_back({1, static_cast<uint8_t>(late)});
    }
    if (late < 0) {
      const std::lock_guard g(g_m);
      g_shut.clear();
    }
    usleep(900000);
    const std::lock_guard g(g_m);
    g_devs.push_back({2, static_cast<uint8_t>(std::stoi(port))});
  }).detach();
  return Usb3Switch::Requested;
}
} // namespace wsdr

namespace fpv {
struct Window::Impl {};
Window::Window(Settings &, bool) : _p(nullptr) {}
Window::~Window() = default;
bool Window::presentation_times() const { return true; }
bool Window::strips() const { return true; }
PictureLayer *Window::layer() const { return nullptr; }
std::function<bool(double, const Overlay &)> g_look; // (seconds, the figures): true ends the run
MenuActions g_menu;                                   // what the menu can do
Settings *g_set = nullptr;                            // ... and its settings
void Window::run(MenuActions actions, int, const std::function<bool(Field &)> &, const std::function<bool()> &stop, const std::function<void(const Shown &)> &,
                 const std::function<Overlay()> &overlay, const StickLine *) {
  g_menu = std::move(actions);
  const auto t0 = std::chrono::steady_clock::now();
  while (!stop() && !g_look(std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(), overlay()))
    usleep(20000);
}
Recorder::Recorder(uint64_t) : _given(0) {}
Recorder::~Recorder() = default;
void Recorder::toggle(bool) {}
void Recorder::say(const std::string &) {}
void Recorder::end() {}
bool Recorder::on() const { return false; }
Recorder::State Recorder::state() const { return {}; }
void Recorder::samples(const int16_t *, size_t, double, int) {}
void Recorder::picture(std::vector<uint8_t>, int, int, double) {}
void Recorder::picture(std::shared_ptr<GpuFrame>, double) {}
bool Recorder::takes_buffers() { return false; }
void show_recording(Overlay &, const Recorder::State &) {}
Sound::Sound() = default;
Sound::~Sound() = default;
void Sound::samples(const int16_t *, size_t, bool) {}
} // namespace fpv

namespace {

struct NoCard : fpv::Card { // the computer's own card, on Wi-Fi all the time
  NoCard() : Card("TEST", "CARD", "none") {}
  bool on() const override { return false; }
  std::unique_ptr<fpv::Adapter> open(int, double, const kp::PictureOpts &, fpv::Picture &) override { throw std::runtime_error("no"); }
  void want(bool) override {}
  bool settle() override { return false; }
  std::string words() const override { return "Off"; }
};

struct OwnCard : fpv::Card { // ... that is still on its way from Wi-Fi: here once it was asked for
  OwnCard() : Card("OWN", "OWN", "all") {}
  bool ours = false, coming = true;
  int tried = 0;
  bool on() const override { return ours; }
  std::unique_ptr<fpv::Adapter> open(int, double, const kp::PictureOpts &, fpv::Picture &) override { throw std::runtime_error("try " + std::to_string(++tried)); }
  void want(bool on) override {
    if (!coming)
      ours = on;
  }
  bool settle() override { return std::exchange(coming, false); }
  std::string words() const override { return ours ? "" : "Off"; }
};

struct SdrCard : fpv::Card { // ... or ours all the time
  SdrCard() : Card("MT7922", "MT7922", "all") {}
  bool on() const override { return true; }
  std::unique_ptr<fpv::Adapter> open(int slot, double gain_db, const kp::PictureOpts &opts, fpv::Picture &pic) override {
    return std::make_unique<fpv::Adapter>(slot, 0x0616, nullptr, 0, true, gain_db, opts, pic);
  }
  void want(bool) override {}
  bool settle() override { return false; }
  std::string words() const override { return ""; }
};

// run_analog until look() has had enough; what it returned
std::string run(const char *name, const std::vector<Dev> &devs, const std::set<std::string> &others, int adapters, std::function<bool(double, const fpv::Overlay &)> look,
                fpv::Card *card = nullptr, fpv::Job rx2 = fpv::Job::Picture, const std::vector<std::string> &replay = {}, fpv::Job own = fpv::Job::Off) {
  g_case = name;
  {
    const std::lock_guard g(g_m);
    g_devs = devs, g_others = others, g_opens.clear();
  }
  fpv::Settings s;
  s.channel_mhz = 5806, s.rx2 = rx2, s.card = own;
  fpv::g_set = &s;
  fpv::Window win(s, false);
  fpv::Sound sound;
  fpv::Recorder rec;
  fpv::UartSticks uart([] { return std::vector<std::string>{}; }, false);
  fpv::Air air;
  fpv::AnalogOptions o;
  o.adapters = adapters, o.replay = replay;
  std::atomic<bool> stop{false};
  bool looked = false;
  fpv::g_look = [&](double t, const fpv::Overlay &v) { return looked = look(t, v); };
  const std::string why = fpv::run_analog(win, s, sound, rec, card, uart, air, o, 0, "", stop);
  CHECK(looked || s.mode() != 0 || !why.empty());
  const std::lock_guard g(g_m);
  CHECK(g_held.empty()); // (all given back)
  return why;
}

int opens(const std::string &place) {
  const std::lock_guard g(g_m);
  return g_opens[place];
}
bool has(const fpv::Overlay &o, const std::string &figure) {
  return std::any_of(o.right.begin(), o.right.end(), [&](const fpv::Figure &f) { return f.text.rfind(figure, 0) == 0; });
}

void both_free(const std::vector<Dev> &devs) {
  const std::string why = run("both free", devs, {}, 2, [&](double t, const fpv::Overlay &o) {
    if (t < 1.5)
      return false;
    CHECK(o.menu.adapters.size() == 2 && has(o, "RX1 searching") && has(o, "RX2 searching") && opens(devs[0].place()) == 1 && opens(devs[1].place()) == 1);
    return true;
  });
  CHECK(why.empty());
}

// One is another program's: the other goes on as RX1, and it joins once it is free
void one_busy(const Dev &busy, const Dev &other, bool busy_first) {
  bool freed = false;
  double joined = 0;
  const std::string why = run("one busy", busy_first ? std::vector{busy, other} : std::vector{other, busy}, {busy.place()}, 2, [&](double t, const fpv::Overlay &o) {
    CHECK(has(o, "RX1 searching"));
    if (!freed) {
      CHECK(has(o, "RX2 not open") && o.menu.adapters.size() == 2 && o.menu.adapters[1].detail.find("busy") != std::string::npos);
      CHECK(o.status.find("cable") == std::string::npos);
      if (t > 1.5) {
        const std::lock_guard g(g_m);
        g_others.clear(), freed = true;
      }
    } else if (has(o, "RX2 searching")) {
      joined = t;
      CHECK(o.menu.adapters[1].detail.find("not open") == std::string::npos);
      return true;
    }
    return t > 6;
  });
  CHECK(why.empty() && joined > 0 && opens(other.place()) == 1 && opens(busy.place()) == 1);
}

const std::vector<Dev> kOneBus{{2, 1}, {2, 2}}, kTwoBuses{{4, 1}, {2, 1}};

void one_wanted() { // and the first is taken: the second
  const std::string why = run("one wanted", kOneBus, {"2-1"}, 1, [](double t, const fpv::Overlay &o) {
    CHECK(o.menu.adapters.size() == 1 && has(o, "RX1 searching"));
    return t > 0.2;
  });
  CHECK(why.empty());
}

void all_busy() { // said at once, for main to try again
  CHECK(run("all busy", kOneBus, {"2-1", "2-2"}, 2, [](double, const fpv::Overlay &) { return true; }).find("did not open") != std::string::npos);
}

void all_busy_card() { // with a card in the computer it runs on, and does not start over by itself
  NoCard card;
  CHECK(run("all busy, a card", kOneBus, {"2-1", "2-2"}, 2, [](double t, const fpv::Overlay &) { return t > 2.5; }, &card).empty());
}

void elrs_busy() { // ExpressLRS is the second one's job, and it is not open: said so
  const std::string why = run("ExpressLRS on the busy one", kOneBus, {"2-2"}, 2, [](double t, const fpv::Overlay &o) {
    CHECK(has(o, "RX1 searching") && o.menu.adapters[1].detail.find("busy") != std::string::npos && o.menu.elrs_note.find("Listening") == std::string::npos);
    return t > 0.2;
  }, nullptr, fpv::Job::Elrs);
  CHECK(why.empty());
}

// An 8812CU has the ExpressLRS of two 8812BUs: they stay on the picture, also while it is gone; back, it listens again
const std::vector<Dev> kWithCu{{2, 1}, {2, 2}, {1, 5, false, true}};
void cu_gone() {
  int step = 0;
  double at = 0;
  bool starts = false;
  const std::string why = run("an 8812CU gone and back", kWithCu, {}, 2, [&](double t, const fpv::Overlay &o) {
    CHECK(has(o, "RX1 searching") && has(o, "RX2 searching"));
    const auto &rows = o.menu.adapters;
    CHECK(rows.size() == 3 && rows[2].title == "RTL8812CU");
    const std::lock_guard g(g_m);
    if (step == 0 && t < 0.5) // (opened after the first second)
      starts = o.menu.elrs_note.find("is starting") != std::string::npos;
    if (step == 0 && g_held.count("1-5"))
      step = 1, at = t;
    else if (step == 1 && t > at + 0.5)
      step = 2, at = t, g_devs = kOneBus, usb_changed();
    else if (step == 2 && t > at + 3) {
      CHECK(rows.size() == 3 && rows[2].detail.find("gone") != std::string::npos && o.menu.elrs_note.find("does not listen") != std::string::npos && g_opens["2-2"] == 1);
      step = 3, g_devs = kWithCu, usb_changed();
    } else if (step == 3 && g_opens["1-5"] == 2)
      step = 4;
    return step == 4 || t > 12;
  }, nullptr, fpv::Job::Elrs);
  CHECK(why.empty() && step == 4 && starts);
}

void card_watched() { // a picture from the computer's card: its lock is told and no page scans over it, whatever the card still says of before
  const auto feed = std::make_unique<fpv::PciFeed>(); // (large)
  fpv::PciFeed &f = *feed;
  struct FeedCard : fpv::Card {
    fpv::PciFeed &f;
    explicit FeedCard(fpv::PciFeed &f) : Card("MT7922", "MT7922", "all"), f(f) {}
    bool on() const override { return true; }
    std::unique_ptr<fpv::Adapter> open(int slot, double gain_db, const kp::PictureOpts &opts, fpv::Picture &pic) override { return std::make_unique<fpv::Adapter>(slot, f, gain_db, opts, pic); }
    void want(bool) override {}
    bool settle() override { return false; }
    std::string words() const override { return "It stopped, and is back with Wi-Fi"; }
  } card(f);
  std::atomic<bool> end{false};
  std::thread sends([&] {
    const std::vector<uint8_t> grey(720 * 576 * 4, 120);
    sim::Transmitter vtx(sim::Transmitter::Standard::Pal, [&] { return sim::Image{grey.data(), 720, 576}; });
    const double from = fpv::now_s();
    uint64_t gen = 1, seq = 0;
    double at = 0;
    for (uint64_t n = 0; !end; n++) {
      const double hz = std::round((f.want_hz > 1e9 ? f.want_hz.load() : 5810e6) / 5e6) * 5e6;
      if (hz != at)
        at = hz, gen++, seq = 0;
      f.meta[n % 512] = {seq++, from + static_cast<double>(n) * 8192 / 20e6, hz, gen};
      vtx.make(8192, std::clamp(5806e6 - hz, -19e6, 19e6), {30, 30}, f.data[n % 512]);
      f.put = n + 1, fpv::feed_wake(f);
      while (fpv::now_s() < from + static_cast<double>(n + 1) * 8192 / 20e6)
        usleep(200);
    }
  });
  bool watched = false;
  run("card watched", {}, {}, 1, [&](double t, const fpv::Overlay &o) {
    watched = o.menu.can_scan && !o.menu.ready && o.menu.tone == fpv::MenuState::Tone::Locked;
    return watched || t > 10;
  }, &card, fpv::Job::Picture, {}, fpv::Job::Picture);
  end = true, sends.join();
  CHECK(watched);
}

void card_says() { // the computer's card that is not to be had for ExpressLRS: the page has its own words
  NoCard card;
  CHECK(run("ExpressLRS on a card that does not come", kOneBus, {}, 2, [&](double t, const fpv::Overlay &o) {
    CHECK(o.menu.elrs_note == card.words());
    return t > 0.2;
  }, &card, fpv::Job::Picture, {}, fpv::Job::Elrs).empty());
}

void listener_waits() { // digital's closes it as long as it is not to listen: it is not "starting" then
  g_case = "a listener that waits";
  {
    const std::lock_guard g(g_m);
    g_devs = kWithCu, g_others.clear();
  }
  fpv::Recorder rec;
  fpv::Sound sound;
  fpv::ElrsLinks links;
  fpv::Settings s;
  s.rx2 = fpv::Job::Elrs;
  fpv::Listener l(sound, rec, links);
  l.close();
  CHECK(l.deaf(s) == fpv::ElrsView::deaf(s));
  l.run(nullptr, "", 20, true);
  CHECK(!l.on() && l.deaf(s).find("is starting") != std::string::npos);
  l.close();
  CHECK(l.deaf(s) == fpv::ElrsView::deaf(s));
}

void cu_shut() { // one that may not be opened leaves ExpressLRS to RX2, until it may
  int step = 0;
  g_shut = {"1-5"};
  const std::string why = run("an 8812CU not to be opened", kWithCu, {}, 2, [&](double t, const fpv::Overlay &o) {
    if (step == 0 && t > 1.5) {
      CHECK(!has(o, "RX2 searching") && o.menu.adapters.size() == 2);
      const std::lock_guard g(g_m);
      step = 1, g_shut.clear();
    } else if (step == 1 && has(o, "RX2 searching") && opens("1-5") == 1)
      step = 2;
    return step == 2 || t > 8;
  }, nullptr, fpv::Job::Elrs);
  CHECK(why.empty() && step == 2);
}

void switch_slow() { // ... nor does the window, in a switch to digital
  double at = 0, last = 0;
  g_slow = true;
  const std::string why = run("a switch with an 8812CU slow to close", kWithCu, {}, 2, [&](double t, const fpv::Overlay &) {
    const auto held = [] { const std::lock_guard g(g_m); return g_held.count("1-5") > 0; };
    last = fpv::steady_s();
    if (at == 0 && held() && t > 1.5)
      at = last, fpv::g_set->digital = true;
    return t > 10;
  }, nullptr, fpv::Job::Elrs);
  CHECK(why.empty() && at > 0 && last - at > 0.8 && fpv::steady_s() - last < 0.8);
}

void cu_slow() { // slow to close: the picture does not wait for it
  int step = 0;
  double at = 0, longest = 0, last = 0;
  g_slow = true;
  const std::string why = run("an 8812CU slow to close", kWithCu, {}, 2, [&](double t, const fpv::Overlay &) {
    longest = std::max(longest, t - std::exchange(last, t));
    const auto held = [] { const std::lock_guard g(g_m); return g_held.count("1-5") > 0; };
    if (step == 0 && held() && t > 1.5)
      step = 1, at = t, longest = 0, fpv::g_set->rx2 = fpv::Job::Picture, fpv::g_menu.jobs();
    else if (step == 1 && !held())
      step = 2, fpv::g_set->rx2 = fpv::Job::Elrs, fpv::g_menu.jobs();
    else if (step == 2 && held())
      step = 3;
    return step == 3 || t > 10;
  }, nullptr, fpv::Job::Elrs);
  CHECK(why.empty() && step == 3 && longest < 0.5);
}

void unplugged() { // and back in another port of the same bus: opened again, the other left alone
  bool out = false, in = false;
  const std::string why = run("unplugged and back", kOneBus, {}, 2, [&](double t, const fpv::Overlay &o) {
    const std::lock_guard g(g_m);
    if (!out && t > 0.3)
      out = true, g_devs = {{2, 1}};
    else if (out && !in && has(o, "RX2 lost"))
      in = true, g_devs = {{2, 1}, {2, 3}};
    else if (in && has(o, "RX2 searching"))
      return true;
    return t > 6;
  });
  CHECK(why.empty() && in && opens("2-1") == 1 && opens("2-3") == 1);
}

void loose_beside_busy() { // the second stays another program's (tried ever more seldom); the first, out for a moment, is back as soon as ever
  double out = 0, back = 0;
  const std::string why = run("loose beside a busy one", kOneBus, {"2-2"}, 2, [&](double t, const fpv::Overlay &o) {
    const std::lock_guard g(g_m);
    if (out == 0 && t > 7.5)
      out = t, g_devs = {{2, 2}};
    else if (out > 0 && has(o, "RX1 lost"))
      g_devs = kOneBus;
    else if (out > 0 && g_opens["2-1"] == 2 && has(o, "RX1 searching"))
      back = t;
    return back > 0 || t > 12;
  });
  CHECK(why.empty() && back > 0 && back - out < 2.5);
}

void banks_lost() { // those the receiver dropped are counted, also once the adapter was away
  int step = 0;
  const std::string why = run("banks lost", {{2, 1}}, {}, 1, [&](double t, const fpv::Overlay &o) {
    const std::string &says = o.menu.adapters.at(0).detail;
    const std::lock_guard g(g_m);
    if (step == 0 && t > 0.3) {
      CHECK(says.find("dropped") == std::string::npos);
      g_drops = 2, step = 1;
    } else if (step == 1) {
      CHECK(says.find("2 banks dropped") != std::string::npos);
      g_devs.clear(), step = 2;
    } else if (step == 2 && has(o, "RX1 lost")) {
      g_devs = {{2, 1}}, step = 3;
    } else if (step == 3 && has(o, "RX1 searching") && says.find("2 banks dropped") != std::string::npos) { // (one look may fall into its opening)
      step = 4;
    }
    return step == 4 || t > 6;
  });
  CHECK(why.empty() && step == 4);
}

// Both away (the ports' power off in sleep); back at USB 2: both (or one a moment after the other: at USB 3 in the end as well), or
// only the second, which then gives the picture
void slept(bool both, bool late = false, bool shut = false) {
  double in = 0, first = 0, second = 0;
  const std::string why = run(late ? "both back at USB 2, one later" : shut ? "both back at USB 2, one not to be opened yet" : both ? "both back at USB 2" : "the second back at USB 2", kOneBus, {}, 2, [&](double t, const fpv::Overlay &o) {
    const std::lock_guard g(g_m);
    if (in == 0 && t > 0.5 && t < 2)
      g_devs = {};
    else if (in == 0 && t >= 2)
      in = t, g_late = late ? 2 : shut ? -1 : 0, g_shut = shut ? std::set<std::string>{"1-1"} : std::set<std::string>{}, g_devs = late ? std::vector<Dev>{{1, 1}} : both ? std::vector<Dev>{{1, 1}, {1, 2}} : std::vector<Dev>{{1, 2}};
    else if (in > 0) {
      first = first == 0 && has(o, "RX1 searching") ? t : first;
      second = second == 0 && has(o, "RX2 searching") ? t : second;
    }
    return (first > 0 && (second > 0 || !both)) || t > 12;
  });
  CHECK(why.empty() && first > 0 && first - in < 4 && (!both || (second > 0 && second - in < 5)));
  CHECK(g_opens.count("1-1") + g_opens.count("1-2") == 0);
}

void moved() { // the second, which was to hear ExpressLRS, is gone, and the first is plugged in there: it goes on with the picture
  double back = 0;
  const std::string why = run("moved to the other's port", kOneBus, {}, 2, [&](double t, const fpv::Overlay &o) {
    const std::lock_guard g(g_m);
    g_devs = t < 0.5 ? kOneBus : t < 2 ? std::vector<Dev>{{2, 1}} : t < 4 ? std::vector<Dev>{} : std::vector<Dev>{{2, 2}};
    if (t > 4.1 && has(o, "RX1 searching"))
      back = t;
    return back > 0 || t > 9;
  }, nullptr, fpv::Job::Elrs);
  CHECK(why.empty() && back > 0);
}

void loose() { // the second, for ExpressLRS, is gone for good, and the first's cable is loose: it stays the first's
  double up = 0, away = 0;
  int drops = 0;
  const std::string why = run("loose, the other gone", kOneBus, {}, 2, [&](double t, const fpv::Overlay &o) {
    const std::lock_guard g(g_m);
    if (away > 0) {
      if (t > away + 0.1)
        away = 0, g_devs = {{1, 1}}; // (as when plugged in)
    } else if (t > 0.5 && (drops == 0 || (up > 0 && t > up + 0.2))) {
      g_devs = {}, away = t, up = 0, drops++;
    } else if (up == 0 && has(o, "RX1 searching")) {
      up = t;
    }
    return drops == 4 || t > 30; // (taken by the second, it does not come back)
  }, nullptr, fpv::Job::Elrs);
  CHECK(why.empty() && drops == 4);
}

// The second, for ExpressLRS, never opened and is gone; the first, moved there, goes on in that place: also when it is out for a
// moment, and when another program had it meanwhile
void same_place(bool busy) {
  int step = 0;
  double at = 0;
  const std::string why = run(busy ? "in the other's place, busy" : "in the other's place", kOneBus, {"2-2"}, 2, [&](double t, const fpv::Overlay &o) {
    const std::lock_guard g(g_m);
    if (step == 0 && t > 1.5)
      step = 1, at = t, g_devs = {}, g_others = {};
    else if (step == 1 && t > at + 1.5)
      step = 2, g_devs = {{1, 2}};
    else if (step == 2 && has(o, "RX1 searching"))
      step = 3, at = t, g_devs = {}, g_others = busy ? std::set<std::string>{"2-2"} : std::set<std::string>{};
    else if (step == 3 && t > at + 1.5)
      step = 4, at = t, g_devs = {{static_cast<uint8_t>(busy ? 1 : 2), 2}};
    else if (step == 4 && t > at + (busy ? 5 : 0))
      step = 5, g_others = {};
    else if (step == 5 && has(o, "RX1 searching"))
      step = 6;
    return step == 6 || t > 35;
  }, nullptr, fpv::Job::Elrs);
  CHECK(why.empty() && step == 6);
}

// The card's stream gives up, twice, the second time with the card not to be opened for a while: each time it is started again,
// with its job, and says so; the 8812BU beside it goes on
void card_stops(fpv::Job job) {
  SdrCard card;
  int step = 0;
  const std::string why = run(job == fpv::Job::Elrs ? "the card stops, ExpressLRS" : "the card stops", {{2, 1}}, {}, 1, [&](double t, const fpv::Overlay &o) {
    const std::string &says = o.menu.adapters.back().detail;
    const std::lock_guard g(g_m);
    CHECK(has(o, "RX1 searching") && says.find("cable") == std::string::npos && o.status.find("cable") == std::string::npos);
    const bool runs = job == fpv::Job::Elrs ? says.rfind("Listens to", 0) == 0 : has(o, "MT7922 searching");
    if (step == 0 && t > 0.3) {
      CHECK(runs && g_opens["card"] == 1);
      g_hung = true, step = 1;
    } else if (step == 1 && (!runs || g_opens["card"] == 2)) {
      step = 2;
      CHECK(runs || says == "It stopped, and is started again");
    } else if (step == 2 && runs) {
      CHECK(g_opens["card"] == 2);
      g_hung = g_card_shut = true, step = 3;
    } else if (step == 3 && says == "It stopped, and does not open: it is busy") {
      g_card_shut = false, step = 4;
    } else if (step == 4 && runs) {
      step = 5;
      CHECK(g_opens["card"] == 3 && g_opens["2-1"] == 1);
    }
    return step == 5 || t > 20;
  }, &card, fpv::Job::Picture, {}, job);
  CHECK(why.empty() && step == 5);
}

// A card that hangs for good: it takes long to close and gives up each time. The window is never held up by it, and in the end the
// menu says what may help; then Off
void card_hangs() {
  SdrCard card;
  double last = 0, longest = 0;
  bool told = false;
  const std::string why = run("the card hangs", {{2, 1}}, {}, 1, [&](double t, const fpv::Overlay &o) {
    longest = std::max(longest, t - last), last = t;
    const std::lock_guard g(g_m);
    if (t > 0.3)
      g_hung = g_dead = true;
    told = told || o.menu.adapters.back().detail.find("set it to Off") != std::string::npos;
    return told || t > 25;
  }, &card, fpv::Job::Picture, {}, fpv::Job::Picture);
  CHECK(why.empty() && told && g_opens["card"] >= 3 && longest < 1);
}

// The computer's own card alone: it scans, too; taken off the picture meanwhile, the scan is over, and with nothing on the picture there is none
void card_scans() {
  SdrCard card;
  int step = 0;
  const std::string why = run("the card alone scans", {}, {}, 2, [&](double t, const fpv::Overlay &o) {
    CHECK(t < 10);
    if (step == 0 && has(o, "MT7922 searching")) {
      CHECK(o.menu.can_scan && !o.menu.scanning);
      fpv::g_menu.scan(), step = 1;
    } else if (step == 1 && o.menu.scanning) {
      fpv::g_set->card = fpv::Job::Off, fpv::g_menu.jobs(), step = 2;
    } else if (step == 2) {
      CHECK(!o.menu.scanning && !o.menu.can_scan);
      fpv::g_menu.scan(), step = 3;
    } else if (step == 3) {
      CHECK(!o.menu.scanning);
      return true;
    }
    return t > 10;
  }, &card, fpv::Job::Picture, {}, fpv::Job::Picture);
  CHECK(why.empty() && step == 3);
}

// Off while a hung card is being opened again (shut: which would fail): closed once, not twice; and on again, now well, nothing of
// before is left
void card_off(bool shut) {
  SdrCard card;
  int step = 0;
  double at = 0, held = 0;
  const auto job = [](fpv::Job j) {
    const auto t0 = std::chrono::steady_clock::now();
    fpv::g_set->card = j, fpv::g_menu.jobs();
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
  };
  const std::string why = run(shut ? "the card, Off meanwhile, shut" : "the card, Off meanwhile", {{2, 1}}, {}, 1, [&](double t, const fpv::Overlay &o) {
    std::unique_lock g(g_m);
    const std::string &says = o.menu.adapters.back().detail;
    if (step == 0 && t > 0.3) {
      g_hung = g_dead = true, g_card_shut = shut, g_closes = 0, step = 2;
    } else if (step == 2 && g_closes > 0) { // (a try has begun)
      g.unlock(), held = job(fpv::Job::Off), g.lock();
      g_hung = g_dead = g_card_shut = false, step = 3;
      g.unlock(), job(fpv::Job::Picture);
    } else if (step == 3 && has(o, "MT7922 searching")) {
      g_hung = true, at = t, step = 4;
    } else if (step == 4 && !has(o, "MT7922 searching")) {
      step = 5;
      CHECK(says == "It stopped, and is started again");
    } else if (step == 5 && has(o, "MT7922 searching")) {
      step = 6, at = t - at;
    }
    return step == 6 || t > 25;
  }, &card, fpv::Job::Picture, {}, fpv::Job::Picture);
  CHECK(why.empty() && step == 6 && held < 2 && at < 3.5);
}

void recordings() { // two played: no adapter is opened, and none looked for again
  char dir[] = "/tmp/fpvnow-adapters-XXXXXX";
  CHECK(mkdtemp(dir) != nullptr);
  const std::string at = std::string(dir) + "/a";
  {
    std::ofstream samples(at + ".u64", std::ios::binary), banks(at + ".banks", std::ios::binary);
    const std::vector<char> bank(8192 * 8);
    for (uint64_t i = 0; i < 100; i++) {
      const struct {
        uint64_t seq;
        double t;
        uint32_t gen;
        float gain;
        uint32_t flags, more;
      } b{i, 1000 + static_cast<double>(i) * 8192 / 40e6, 1, 0, 0, 0};
      samples.write(bank.data(), static_cast<std::streamsize>(bank.size())), banks.write(reinterpret_cast<const char *>(&b), sizeof b);
    }
  }
  const std::string why = run("recordings", kOneBus, {}, 2, [](double t, const fpv::Overlay &o) {
    CHECK(has(o, "RX1 searching") && has(o, "RX2 searching"));
    return t > 2.5;
  }, nullptr, fpv::Job::Picture, {at, at});
  CHECK(why.empty() && opens("2-1") == 0 && opens("2-2") == 0);
  std::filesystem::remove_all(dir);
}

// The first out for `gone` s beside one that does not open the whole time (another program's, or no access to it): back at once
void out_beside(bool shut, double gone) {
  double out = 0, in = 0, back = 0;
  if (shut)
    g_shut = {"2-2"};
  const std::string why = run(shut ? "out beside a shut one" : "out beside a busy one", kOneBus, shut ? std::set<std::string>{} : std::set<std::string>{"2-2"}, 2, [&](double t, const fpv::Overlay &o) {
    const std::lock_guard g(g_m);
    if (out == 0 && t > 1.5)
      out = t, g_devs = {{2, 2}};
    else if (out > 0 && in == 0 && t > out + gone)
      in = t, g_devs = kOneBus;
    else if (in > 0 && g_opens["2-1"] == 2 && has(o, "RX1 searching"))
      back = t;
    return back > 0 || t > 1.5 + gone + 5;
  });
  CHECK(why.empty() && back > 0 && back - in < 2.5);
}

void both_lost() { // the first has gone to another program (tried ever more seldom); the second, out for a moment, does not wait for that
  double first = 0, out = 0, in = 0, back = 0;
  const std::string why = run("one taken, the other loose", kOneBus, {}, 2, [&](double t, const fpv::Overlay &o) {
    const std::lock_guard g(g_m);
    if (first == 0 && t > 0.5)
      first = t, g_devs = {{2, 2}};
    else if (first > 0 && g_others.empty() && has(o, "RX1 lost"))
      g_devs = kOneBus, g_others = {"2-1"};
    else if (first > 0 && out == 0 && t > 9.5) // (its tries by now: about 1, 3, 7 and 15 s after)
      out = t, g_devs = {{2, 1}};
    else if (out > 0 && in == 0 && has(o, "RX2 lost"))
      in = t, g_devs = kOneBus;
    else if (in > 0 && g_opens["2-2"] == 2 && has(o, "RX2 searching"))
      back = t;
    return back > 0 || t > 15;
  });
  CHECK(why.empty() && back > 0 && back - in < 2.5);
}

// An MT7921AU is there too: the 8812BU is RX1, though libusb has it last. Gone and back, it is the MT7921AU again, and no
// 8812BU in its place is taken for it
void with_mt() {
  int step = 0;
  double at = 0;
  const std::vector<Dev> all{{2, 1, true}, {2, 2}};
  const std::string why = run("an MT7921AU beside an 8812BU", all, {}, 2, [&](double t, const fpv::Overlay &o) {
    const std::lock_guard g(g_m);
    const auto &rows = o.menu.adapters;
    CHECK(rows.size() == 2 && rows[0].title.find("8812BU") != std::string::npos && rows[1].title.find("MT7921AU") != std::string::npos);
    if (step == 0 && t > 0.3) {
      CHECK(has(o, "RX1 searching") && has(o, "RX2 searching") && !g_rs.agc);
      step = 1, g_devs = {{2, 2}};
    } else if (step == 1 && has(o, "RX2 lost")) {
      step = 2, at = t, g_devs = {{2, 1}, {2, 2}};
    } else if (step == 2 && t > at + 3) {
      CHECK(has(o, "RX2 lost") && g_opens["2-1"] == 1);
      step = 3, g_devs = {{2, 2}, {2, 3, true}};
    } else if (step == 3 && has(o, "RX2 searching")) {
      CHECK(g_opens["2-3"] == 1 && g_opens["2-2"] == 1);
      step = 4;
    }
    return step == 4 || t > 12;
  });
  CHECK(why.empty() && step == 4);
}

void mt_moved() { // both gone, the MT7921AU back in another port, the 8812BU not: it is opened there, as RX2
  int step = 0;
  const std::string why = run("an MT7921AU moved, the 8812BU gone", {{2, 1}, {2, 2, true}}, {}, 2, [&](double t, const fpv::Overlay &o) {
    const std::lock_guard g(g_m);
    if (step == 0 && t > 0.3) {
      CHECK(has(o, "RX1 searching") && has(o, "RX2 searching"));
      step = 1, g_devs.clear();
    } else if (step == 1 && has(o, "RX1 lost") && has(o, "RX2 lost")) {
      step = 2, g_devs = {{2, 3, true}};
    } else if (step == 2 && has(o, "RX2 searching")) {
      CHECK(has(o, "RX1 lost") && g_opens["2-3"] == 1);
      step = 3;
    }
    return step == 3 || t > 12;
  });
  CHECK(why.empty() && step == 3);
}

void mt_elrs() { // on ExpressLRS by the chip's own gain control, on the picture not
  int step = 0;
  const std::string why = run("ExpressLRS on an MT7921AU", {{2, 1}, {2, 2, true}}, {}, 2, [&](double t, const fpv::Overlay &) {
    const auto agc = [] { const std::lock_guard g(g_m); return g_rs.agc; };
    if (step == 0 && t > 0.5) {
      CHECK(agc());
      step = 1, fpv::g_set->rx2 = fpv::Job::Picture, fpv::g_menu.jobs();
    } else if (step == 1 && t > 1) {
      CHECK(!agc());
      step = 2;
    }
    return step == 2;
  }, nullptr, fpv::Job::Elrs);
  CHECK(why.empty());
}

void mt_alone() { // busy at first, with a card in the computer: said by its name
  NoCard card;
  CHECK(run("an MT7921AU alone", {{2, 1, true}}, {}, 2, [](double t, const fpv::Overlay &o) {
    CHECK(o.menu.adapters.size() == 2 && has(o, "RX1 searching") && o.menu.can_scan && o.menu.gain_max == 49);
    return t > 0.5;
  }, &card).empty());
  CHECK(run("an MT7921AU alone, busy", {{2, 1, true}}, {"2-1"}, 2, [](double, const fpv::Overlay &) { return true; }).rfind("The MT7921AU did not open", 0) == 0);
}

// A whole scan by an MT7921AU, which gives no bank with its centre outside its bands, as the chip: it comes to its end
void mt_scan() {
  g_case = "an MT7921AU scans";
  g_devs = {{2, 1, true}};
  fpv::Recorder rec;
  fpv::Sound sound;
  fpv::Picture none(1, false, rec, sound);
  const fpv::Plugged p{2, 1, 0x0e8d, 0x7961, "1", true, true, "MT7921AU"};
  fpv::Adapter a(0, p.chip(), &p, 5806e6, true, 20, {}, none);
  a.scan();
  std::vector<uint64_t> bank(8192);
  for (size_t i = 0; i < bank.size(); i++)
    bank[i] = (i * 2654435761u >> 7) & 0x00f00f00f00f; // (some noise)
  wsdr::BankMeta m;
  m.fs = 40e6, m.paths = 2;
  double top = 0;
  int silent = 0;
  const double end = fpv::steady_s() + 60; // (a slow computer with all cases at once: over 10 s)
  for (int k = 0; fpv::steady_s() < end && !a.scan_state().done && silent < 200; k++) {
    double hz;
    {
      const std::lock_guard g(g_m);
      hz = g_rs.freq, m.cfg = g_cfg;
    }
    const double centre = std::round(hz / 5e6) * 5e6;
    if (wsdr::mt_band(wsdr::mt_chip(wsdr::kPidMt7921), centre) < 0) {
      silent++, usleep(5000);
      continue;
    }
    top = std::max(top, centre), silent = 0;
    m.centre_hz = centre, m.seq = static_cast<uint64_t>(k), m.gen = m.cfg;
    g_sink(reinterpret_cast<const uint8_t *>(bank.data()), bank.size() * 8, m);
    usleep(100); // (four times as fast as it is)
  }
  const auto st = a.scan_state();
  CHECK(st.done && st.step >= 30 && st.step == st.steps && top == 5945e6);
}

// Sim: no adapter is opened for its picture; its Radio opens one on USB or the computer's own card for ExpressLRS, and lets go of it
void sim_radio() {
  g_case = "sim radio";
  g_devs = {{2, 1}, {3, 1, false, true}}; // an 8812BU, an 8812CU
  fpv::Settings s;
  s.set_mode(2);
  fpv::g_set = &s;
  fpv::Window win(s, false);
  fpv::Sound sound;
  fpv::Recorder rec;
  fpv::UartSticks uart([] { return std::vector<std::string>{}; }, false);
  fpv::Air air;
  SdrCard sim;
  OwnCard own;
  fpv::AnalogOptions o;
  o.sim = true, o.own = &own;
  std::atomic<bool> stop{false};
  int step = 0;
  double since = 0, longest = 0, last = 0;
  g_slow = true; // (the 8812CU takes a second to close: neither the picture nor the menu waits for it)
  const auto held = [](const char *place) {
    const std::lock_guard g(g_m);
    return g_held.count(place) > 0;
  };
  fpv::g_look = [&](double t, const fpv::Overlay &v) {
    const auto next = [&] { step++, since = t; };
    CHECK(t - since < 6);
    if (t - since > 6)
      return true;
    longest = std::max(longest, t - std::exchange(last, t));
    CHECK(!own.ours || !held("3-1")); // (taken only once the other one is free)
    CHECK(sound.wanted() == fpv::Sound::Of::Off); // (the output is the game's)
    const auto offers = [&](fpv::AdapterRow::Kind k) { return std::any_of(v.menu.adapters.begin(), v.menu.adapters.end(), [&](const fpv::AdapterRow &r) { return r.kind == k; }); };
    if (step == 0 && t > 2.5) { // on UART: nothing is opened, and both are offered
      CHECK(!held("2-1") && !held("3-1") && offers(fpv::AdapterRow::Kind::Elrs) && offers(fpv::AdapterRow::Kind::Card) && v.menu.adapters.size() == 2 && !own.ours);
      s.uart = false, s.rx2 = fpv::Job::Elrs, fpv::g_menu.jobs(), next();
    } else if (step == 1 && held("3-1") && v.menu.elrs_note.find("Looking for links") != std::string::npos) { // the 8812CU first
      CHECK(!held("2-1"));
      s.rx2 = fpv::Job::Picture, s.card = fpv::Job::Elrs, fpv::g_menu.jobs(), next();
    } else if (step == 2 && own.ours && own.tried > 0 && v.menu.elrs_note.rfind("try ", 0) == 0) { // (why it does not open: there is no Signal tab to say it)
      s.card = fpv::Job::Off, s.rx2 = fpv::Job::Elrs, fpv::g_menu.jobs(), next();
    } else if (step == 3 && held("3-1")) {
      CHECK(!own.ours);
      const std::lock_guard g(g_m);
      std::erase_if(g_devs, [](const Dev &d) { return d.cu; });
      next(), usb_changed();
    } else if (step == 4 && held("2-1")) { // unplugged: the other one
      s.rx2 = fpv::Job::Picture, fpv::g_menu.jobs(), next();
    } else if (step == 5 && t - since > 1.2) {
      CHECK(!held("2-1") && !own.ours && v.menu.elrs_note == "Off");
      next();
    }
    return step == 6;
  };
  CHECK(fpv::run_analog(win, s, sound, rec, &sim, uart, air, o, 0, "", stop).empty() && step == 6 && longest < 0.5);
  CHECK(g_held.empty());
}

} // namespace

int main() {
  std::vector<std::function<void()>> cases{one_wanted, all_busy, all_busy_card, elrs_busy, unplugged, loose_beside_busy, both_lost, recordings, banks_lost, moved, loose, card_hangs};
  cases.push_back(with_mt);
  cases.push_back(mt_moved);
  cases.push_back(mt_elrs);
  cases.push_back(mt_alone);
  cases.push_back(mt_scan);
  cases.push_back(card_scans);
  cases.push_back([] { card_off(false); });
  cases.push_back([] { card_off(true); });
  cases.push_back([] { card_stops(fpv::Job::Picture); });
  cases.push_back([] { card_stops(fpv::Job::Elrs); });
  cases.push_back([] { same_place(false); });
  cases.push_back([] { same_place(true); });
  cases.push_back([] { slept(true); });
  cases.push_back([] { slept(true, true); });
  cases.push_back([] { slept(true, false, true); });
  cases.push_back([] { slept(false); });
  cases.push_back([] { out_beside(true, 1); });
  cases.push_back([] { out_beside(false, 8); });
  for (const auto &d : {kOneBus, kTwoBuses}) {
    cases.push_back([d] { both_free(d); });
    cases.push_back([d] { one_busy(d[0], d[1], true); });
    cases.push_back([d] { one_busy(d[1], d[0], false); });
  }
  cases.push_back(sim_radio);
  cases.push_back(cu_gone);
  cases.push_back(card_says);
  cases.push_back(card_watched);
  cases.push_back(listener_waits);
  cases.push_back(cu_shut);
  cases.push_back(cu_slow);
  cases.push_back(switch_slow);
  // Each in a process of its own, all at once: they only wait
  std::vector<pid_t> all;
  for (const auto &c : cases)
    if (const pid_t p = fork(); p == 0) {
      char dir[] = "/tmp/fpvnow-usb-XXXXXX";
      if (mkdtemp(dir))
        g_usb = dir;
      c();
      std::error_code ec;
      if (!g_usb.empty())
        std::filesystem::remove_all(g_usb, ec);
      std::fflush(stdout);
      _exit(g_fail ? 1 : 0);
    } else {
      all.push_back(p);
    }
  int bad = 0;
  for (const pid_t p : all) {
    int status = 0;
    waitpid(p, &status, 0);
    bad += status != 0;
  }
  std::printf("%d of %zu cases failed\n", bad, all.size());
  return bad ? 1 : 0;
}
