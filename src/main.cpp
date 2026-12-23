// SPDX-License-Identifier: GPL-2.0-only
// fpvNOW: a low-latency analog FPV viewer. One or two RTL8812BUs on an analog transmitter, the picture in a Wayland window,
// and how long each field took from the adapter to the screen. A MediaTek card (MT7922 or MT7921) in SDR mode can join the
// picture too; the second 8812BU or the card can listen for an ExpressLRS link instead, its figures on the picture.
// Each adapter's job: the menu's Signal tab.
//   fpvnow [--mhz 5806] [--adapters 1|2] [--gain 20] [--vsync] [--window] [--menu channel|view|picture|signal|elrs] [--scan] [--seconds S] [--log FILE.csv]
#include <libusb.h>

#include <algorithm>
#include <atomic>
#include <thread>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <future>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

#include "decode.h"
#include "mt_mode.h"
#include "osd.h"
#include "mt_chip.h"
#include "session.h"
#include "usbmode.h"
#include "window.h"

namespace {

std::atomic<bool> g_stop{false};
// The MediaTek card left with no driver (a switch to SDR mode stopped half way): how to get Wi-Fi and Bluetooth back
constexpr const char *kMtBack = "sudo modprobe -a mt7921e btusb; sudo rfkill unblock bluetooth brings Wi-Fi and Bluetooth back";

// The 8812BUs plugged in: where each is, whether at USB 3, and (check_open) whether it can be opened yet (udev sets a
// new device's permissions just after it appears)
struct Plugged {
  int bus, devnum;
  std::string port; // port path: "1", "1.2"
  bool usb3, can_open;
};
std::vector<Plugged> plugged_8812bus(bool check_open = false) {
  std::vector<Plugged> v;
  libusb_context *ctx = nullptr;
  if (libusb_init(&ctx) != 0)
    return v;
  libusb_device **list = nullptr;
  const ssize_t n = libusb_get_device_list(ctx, &list);
  for (ssize_t i = 0; i < n; i++) {
    libusb_device_descriptor d;
    if (libusb_get_device_descriptor(list[i], &d) != 0 || wsdr::realtek_pid(d.idVendor, d.idProduct) != wsdr::kPid8812bu)
      continue;
    uint8_t path[8];
    const int k = libusb_get_port_numbers(list[i], path, sizeof path);
    std::string port;
    for (int j = 0; j < k; j++)
      port += (j ? "." : "") + std::to_string(path[j]);
    libusb_device_handle *h = nullptr;
    const bool can_open = !check_open || libusb_open(list[i], &h) == 0;
    if (h)
      libusb_close(h);
    v.push_back({libusb_get_bus_number(list[i]), libusb_get_device_address(list[i]), port,
                 libusb_get_device_speed(list[i]) >= LIBUSB_SPEED_SUPER, can_open});
  }
  libusb_free_device_list(list, 1);
  libusb_exit(ctx);
  return v;
}

// The buses the 8812BUs are on (one adapter a bus here; wifi-sdr's open picks it by bus). One at USB 2 (each comes up
// so when plugged in, and gives a fraction of the samples there: a picture with gaps, no colour) is switched to USB 3
// first, as wsdr-studio and the kernel driver do: it re-enumerates on the SuperSpeed side of its port, and stays so
// until it is unplugged. A port or cable without USB 3 brings it back at USB 2. Switched
// even if its chip says it has tried (one that kept its power and fell back to USB 2 says so, and would go to USB 3 in
// the middle of the open). in_use: buses left alone, not listed.
std::vector<int> adapter_buses(const std::vector<int> &in_use = {}) {
  const auto plugged = [&](bool check_open) {
    std::vector<Plugged> v = plugged_8812bus(check_open);
    std::erase_if(v, [&](const Plugged &a) { return std::count(in_use.begin(), in_use.end(), a.bus) > 0; });
    return v;
  };
  std::vector<Plugged> now = plugged(false);
  const size_t before = now.size();
  std::vector<Plugged> asked;
  for (const Plugged &a : now)
    if (!a.usb3) {
      std::string why;
      const wsdr::Usb3Switch sw = wsdr::request_usb3(wsdr::kPid8812bu, a.bus, a.port, &why, true);
      std::fprintf(stderr, "8812BU on bus %d port %s at USB 2: switch to USB 3 %s%s%s\n", a.bus, a.port.c_str(),
                   wsdr::usb3_switch_name(sw), why.empty() ? "" : ": ", why.c_str());
      if (sw == wsdr::Usb3Switch::Requested)
        asked.push_back(a);
    }
  if (!asked.empty()) { // (back once each asked one is gone from where it was, as many as before, all openable: up to 8 s)
    for (int i = 0; i < 40 && !g_stop; i++) {
      std::this_thread::sleep_for(std::chrono::milliseconds(200));
      now = plugged(true);
      const bool gone = std::none_of(asked.begin(), asked.end(), [&](const Plugged &a) {
        return std::any_of(now.begin(), now.end(), [&](const Plugged &b) { return b.bus == a.bus && b.devnum == a.devnum; });
      });
      if (gone && now.size() >= before && std::all_of(now.begin(), now.end(), [](const Plugged &b) { return b.can_open; }))
        break;
    }
    for (const Plugged &b : now)
      std::fprintf(stderr, "8812BU on bus %d port %s: %s\n", b.bus, b.port.c_str(),
                   b.usb3 ? "USB 3" : "USB 2 (a USB 2 port or cable? fewer samples: a picture with gaps, no colour)");
  }
  std::vector<int> buses;
  for (const Plugged &b : now)
    buses.push_back(b.bus);
  std::sort(buses.begin(), buses.end());
  return buses;
}

struct Spread {
  std::vector<double> v;
  void add(double x) { v.push_back(x); }
  std::string ms() {
    if (v.empty())
      return "-";
    std::sort(v.begin(), v.end());
    const auto at = [&](double q) { return 1e3 * v[std::min(v.size() - 1, static_cast<size_t>(q * v.size()))]; };
    char b[96];
    std::snprintf(b, sizeof b, "median %5.1f, 90 %% %5.1f, max %5.1f ms", at(0.5), at(0.9), 1e3 * v.back());
    return b;
  }
};

} // namespace

int main(int argc, char **argv) {
  // The settings as the menu left them; the options below change them for this run (and they are kept if the menu
  // then sets anything)
  fpv::Settings s = fpv::Settings::load();
  double mhz = s.channel_mhz, seconds = 0; // (mhz: what is watched; a recording's own may be off the channel)
  int want = 2;
  bool fullscreen = true;
  int menu_tab = -1;
  bool scan_first = false;
  std::string log;
  std::vector<std::string> replay;
  for (int i = 1; i < argc; i++) {
    const std::string a = argv[i];
    const auto next = [&]() -> const char * {
      if (i + 1 >= argc) {
        std::fprintf(stderr, "%s needs a value\n", a.c_str());
        std::exit(2);
      }
      return argv[++i];
    };
    if (a == "--mhz") mhz = std::atof(next());
    else if (a == "--adapters") want = std::atoi(next());
    else if (a == "--gain") s.gain_db = std::atoi(next()), s.gain_auto = false;
    else if (a == "--seconds") seconds = std::atof(next());
    else if (a == "--log") log = next();
    else if (a == "--replay") replay.push_back(next());
    else if (a == "--vsync") s.vsync = true;
    else if (a == "--window") fullscreen = false;
    else if (a == "--scan") scan_first = true; // start with a scan
    else if (a == "--menu") { // start with the menu open on a tab
      const std::string tab = next();
      menu_tab = tab == "view" ? 1 : tab == "picture" ? 2 : tab == "signal" ? 3 : tab == "elrs" ? 4 : 0;
    }
    else {
      std::fprintf(stderr, "usage: fpvnow [--mhz 5806] [--adapters 1|2] [--gain 20] [--vsync] [--window] [--menu channel|view|picture|signal|elrs] [--scan] [--seconds S] [--log FILE.csv] [--replay PREFIX]...\n");
      return 2;
    }
  }
  for (int sig : {SIGINT, SIGTERM, SIGHUP, SIGQUIT}) // (an end as any: the MediaTek card back to Wi-Fi first)
    std::signal(sig, [](int) { g_stop = true; });
  // A write to a closed connection (the X server gone mid-draw): an error, not the end, so that the cleanup runs. A
  // handler rather than SIG_IGN: the scripts it starts get the default back
  std::signal(SIGPIPE, [](int) {});
  if (mhz > 0 && mhz != s.channel_mhz) { // (--mhz: on its channel, if it is one)
    if (const fpv::Channel *ch = fpv::channel_at(static_cast<int>(std::lround(mhz)), s.band))
      s.band = ch->band;
    s.channel_mhz = static_cast<int>(std::lround(mhz));
  }

  if (!replay.empty())
    want = static_cast<int>(replay.size());
  std::vector<int> buses = replay.empty() ? adapter_buses() : std::vector<int>(want, -1);
  if (buses.empty()) {
    std::fprintf(stderr, "no RTL8812BU found\n");
    return 1;
  }
  if (static_cast<int>(buses.size()) < want) // (fewer than asked for: those there are)
    want = static_cast<int>(buses.size());
  buses.resize(want);
  // The MediaTek card (MT7922 or MT7921): a slot of its own in the picture, used while its job is the picture. Its jobs
  // need SDR mode: switched to it for one (mt_mode.h), and back to Wi-Fi when its job is Off again or at the end, if
  // fpvNOW switched it (mt_ours: its SDR module is in, by a switch here)
  uint16_t mt_pid = replay.empty() ? wsdr::mt_card_pid() : 0; // (0: in Wi-Fi mode)
  const std::string mt_name = replay.empty() ? fpv::mt_card() : "";
  const int mt_slot = want;
  fpv::MtMode mt_mode;
  bool mt_ours = false, mt_switching = false;
  // (the picture and the links before the adapters that feed them: those go first)
  fpv::Picture pic(want + (mt_name.empty() ? 0 : 1), !s.vsync);
  fpv::ElrsLinks links; // ExpressLRS: the second 8812BU's job, or the card's
  int mine_was = -1;    // the link the binding phrase gave last (a new one is put on the picture)
  bool rx2_elrs = false;
  std::unique_ptr<fpv::Adapter> mt_rx; // (open while it has a job)
  fpv::Job mt_job = fpv::Job::Off;
  std::string mt_error;
  std::vector<std::unique_ptr<fpv::Adapter>> adapters; // the 8812BUs
  const auto takes = [&](size_t i) { return rx2_elrs && i == 1; }; // (8812BU i: on ExpressLRS)
  const auto elrs_listening = [&] { return rx2_elrs || mt_job == fpv::Job::Elrs; };
  const auto watching = [&] { // the adapters on the picture
    std::vector<fpv::Adapter *> v;
    for (size_t i = 0; i < adapters.size(); i++)
      if (!takes(i))
        v.push_back(adapters[i].get());
    if (mt_rx && mt_job == fpv::Job::Picture)
      v.push_back(mt_rx.get());
    return v;
  };
  // Without Vsync the picture goes up in strips, as it is decoded (and merged: kp::FieldMerge::strip)
  const auto strips_now = [&] { return !s.vsync; };
  const auto picture_opts = [&] {
    return kp::PictureOpts{.comb = s.comb, .smooth_lines = s.smooth_lines, .hold_torn = s.hold_torn, .auto_levels = s.auto_levels,
                           .noise_filter = s.noise_filter, .follow_carrier = s.weak_recovery}; // (strips: the Picture's)
  };
  double base = 0; // (replays: the latest first bank of them, so that all play from one moment)
  double end = 1e300;
  for (const std::string &r : replay) {
    base = std::max(base, fpv::Adapter::first_time(r));
    end = std::min(end, fpv::Adapter::last_time(r));
  }
  const double start = fpv::now_s() + 0.2;
  try {
    for (int i = 0; i < want; i++) {
      if (!replay.empty()) {
        adapters.push_back(std::make_unique<fpv::Adapter>(i, replay[i], mhz * 1e6, picture_opts(), pic, start, base, end - base));
        std::fprintf(stderr, "adapter %d: %s, played\n", i, replay[i].c_str());
        continue;
      }
      adapters.push_back(std::make_unique<fpv::Adapter>(i, wsdr::kPid8812bu, buses[i], mhz * 1e6, s.gain_auto, s.gain_db, picture_opts(), pic));
      std::fprintf(stderr, "adapter %d: bus %d, %s\n", i, buses[i], adapters.back()->describe().c_str());
    }
  } catch (const std::exception &e) {
    std::fprintf(stderr, "open: %s\n", e.what());
    return 1;
  }

  FILE *csv = log.empty() ? nullptr : std::fopen(log.c_str(), "w");
  if (csv)
    std::fprintf(csv, "seq,t_first,t_last,t_decoded,t_swapped,t_presented,vsync,zero_copy\n");
  Spread decode, swap, glass, top;
  uint64_t drawn = 0, shown = 0, discarded = 0, last_seq = 0, skipped = 0;
  int code = 0;
  std::deque<double> recent; // the last 50 fields' capture -> on the screen (s)

  // What the menu does: a channel watched by every adapter; a scan by the first (the others parked), then the channel
  // it chose; the decoders' switches; the gain
  bool scanning = false, scanned = false;
  std::vector<fpv::Found> found;
  const auto tune = [&] {
    mhz = s.channel_mhz;
    scanning = false;
    for (fpv::Adapter *a : watching())
      a->tune(mhz * 1e6);
  };
  fpv::MenuActions actions;
  actions.quit = [] { g_stop = true; };
  actions.tune = tune;
  actions.scan = [&] {
    scanning = true;
    for (fpv::Adapter *a : watching())
      if (a != adapters[0].get())
        a->park();
    adapters[0]->scan();
  };
  // The adapters' jobs as the settings say (the menu's Signal tab): the second 8812BU to ExpressLRS and back; the
  // MediaTek card the same once opened (in SDR mode), closed when Off
  const auto to_job = [&](fpv::Adapter &a, fpv::Job job) {
    if (job == fpv::Job::Elrs) {
      a.listen_elrs(&links);
      return;
    }
    a.set_picture(picture_opts()); // (as set meanwhile: the picture's settings reach only the adapters on it)
    if (mhz > 0 && !scanning)
      a.tune(mhz * 1e6);
    else
      a.park();
  };
  actions.jobs = [&] {
    const bool rx2 = replay.empty() && adapters.size() >= 2 && s.rx2 == fpv::Job::Elrs;
    const fpv::Job mt = mt_pid && !mt_switching ? s.mt : fpv::Job::Off; // (opened once in SDR mode)
    if (rx2 != rx2_elrs || mt != mt_job)
      links.clear();
    if (rx2 != rx2_elrs) {
      rx2_elrs = rx2;
      to_job(*adapters[1], rx2 ? fpv::Job::Elrs : fpv::Job::Picture);
    }
    if (mt != mt_job) {
      mt_error.clear();
      if (mt == fpv::Job::Off) {
        mt_rx.reset();
        pic.leave(mt_slot); // (not waited for)
      } else if (!mt_rx) {
        try { // (its own gain control; parked until its job)
          mt_rx = std::make_unique<fpv::Adapter>(mt_slot, mt_pid, -1, 0, true, 0, picture_opts(), pic);
        } catch (const std::exception &e) {
          mt_error = e.what();
          std::fprintf(stderr, "%s: %s\n", mt_name.c_str(), e.what());
        }
      }
      if (mt_rx && mt != fpv::Job::Off)
        to_job(*mt_rx, mt);
      mt_job = mt_rx ? mt : fpv::Job::Off;
    }
    if (!mt_name.empty() && !mt_switching) { // the card to SDR mode for a job, or back to Wi-Fi with none
      if (s.mt != fpv::Job::Off && !mt_pid)
        mt_mode.start(true), mt_switching = true;
      else if (s.mt == fpv::Job::Off && mt_ours)
        mt_mode.start(false), mt_switching = true;
    }
  };
  // An 8812BU that went away (unplugged, or its port off while the PC slept), opened again once it is back, on whatever
  // bus, with the channel, gain and job it had: looked for once a second, on a thread of its own (the switch to USB 3 and
  // the open take seconds; another adapter's picture goes on). One that keeps failing or going away: each try within a
  // minute of the last doubles the wait for the next, 30 s at most
  std::future<bool> back; // (after what it uses: waited for before that goes)
  size_t back_i = 0;
  std::string back_error; // (the last try's, said once)
  double back_tried = 0, back_wait = 1;
  const auto reconnect = [&] {
    if (back.valid()) {
      if (back.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
        return;
      const auto tried = [&] {
        const double now = fpv::now_s();
        back_wait = now - back_tried < 60 ? std::min(30., 2 * back_wait) : 1;
        back_tried = now;
      };
      try {
        if (back.get()) {
          tried();
          std::fprintf(stderr, "adapter %zu: back, bus %d, %s\n", back_i, buses[back_i], adapters[back_i]->describe().c_str());
          back_error.clear();
        }
      } catch (const std::exception &e) {
        tried();
        if (back_error != e.what())
          std::fprintf(stderr, "adapter %zu: not open again yet: %s\n", back_i, e.what());
        back_error = e.what();
      }
    }
    const auto gone = std::find_if(adapters.begin(), adapters.end(), [](const auto &a) { return a->lost(); });
    if (gone == adapters.end() || fpv::now_s() < back_tried + back_wait)
      return;
    back_i = static_cast<size_t>(gone - adapters.begin());
    std::vector<int> in_use;
    std::vector<fpv::Adapter *> lost;
    for (size_t i = 0; i < adapters.size(); i++)
      if (adapters[i]->lost())
        lost.push_back(adapters[i].get());
      else
        in_use.push_back(buses[i]);
    back = std::async(std::launch::async, [a = gone->get(), &bus = buses[back_i], in_use, lost] {
      std::vector<Plugged> now = plugged_8812bus(true);
      std::erase_if(now, [&](const Plugged &p) { return std::count(in_use.begin(), in_use.end(), p.bus) > 0; });
      if (now.empty() || std::any_of(now.begin(), now.end(), [](const Plugged &p) { return !p.can_open; })) // (just plugged in)
        return false;
      for (fpv::Adapter *l : lost) // (all: the one that is back may be another's)
        l->let_go();
      std::string why = "it did not come back from the switch to USB 3";
      for (const int b : adapter_buses(in_use)) { // (one may be another program's)
        if (g_stop)
          return false;
        try {
          a->reopen(b);
          bus = b;
          return true;
        } catch (const std::exception &e) {
          why = e.what();
        }
      }
      throw std::runtime_error(why);
    });
  };
  // A switch of the card's mode, once over: its mode now, and whether it is fpvNOW's to switch back (its SDR module in,
  // whole or half way: an undone switch to Wi-Fi, or one to SDR mode that stopped after loading it). True: just over
  const auto mt_settle = [&] {
    if (!mt_switching || mt_mode.state() == fpv::MtMode::State::Running)
      return false;
    mt_switching = false;
    mt_pid = wsdr::mt_card_pid();
    mt_ours = fpv::mt_sdr_module();
    return true;
  };
  actions.picture = [&] {
    pic.set_strips(strips_now());
    for (fpv::Adapter *a : watching())
      a->set_picture(picture_opts());
  };
  actions.gain = [&] {
    for (auto &a : adapters)
      a->set_gain(s.gain_auto, s.gain_db);
  };
  // A scan over: less a strong VTX's copies (a signal within 15 MHz of one at least 2 dB stronger, but for the channel
  // watched: fpvDROID's Pilots), then the channel watched before if it saw video there, else the strongest it saw;
  // nothing seen, the one watched before all the same (fpvDROID's finish_scan)
  const auto scan_over = [&](const fpv::Adapter::ScanState &st) {
    scanned = true;
    found.clear();
    const auto watched = [&](double f) { return s.channel_mhz > 0 && std::abs(f - s.channel_mhz) < 4; };
    const fpv::Scanner::Found *best = nullptr, *before = nullptr;
    for (const fpv::Scanner::Found &f : st.found) {
      if (!watched(f.mhz) &&
          std::any_of(st.found.begin(), st.found.end(), [&](const auto &k) { return std::abs(k.mhz - f.mhz) < 15 && k.snr_db >= f.snr_db + 2; })) {
        std::fprintf(stderr, "scan: %.1f MHz taken as a copy of a stronger VTX\n", f.mhz);
        continue;
      }
      found.push_back({f.mhz, f.snr_db});
      if (!best || f.snr_db > best->snr_db)
        best = &f;
      if (watched(f.mhz))
        before = &f;
    }
    if (const fpv::Scanner::Found *pick = before ? before : best)
      s.watch(pick->mhz);
    if (s.channel_mhz > 0)
      tune();
    scanning = false;
  };

  // The figures, in fpvDROID's words: the channel's on the left (its name, frequency, format, how old the picture is
  // on the screen), the link's on the right (each adapter's lines' S/N and, merged, its share; the lock; the gain);
  // and what the menu shows
  const auto overlay = [&] {
    fpv::Overlay o;
    fpv::MenuState &m = o.menu;
    char b[96];
    if (scanning) {
      const fpv::Adapter::ScanState st = adapters[0]->scan_state();
      if (st.done)
        scan_over(st);
      else if (adapters[0]->lost()) { // (no step will come, and none is to once it is back)
        scanning = false;
        if (s.channel_mhz > 0)
          tune();
        else
          adapters[0]->park();
      } else
        m.scan_step = st.step, m.scan_steps = st.steps;
    }
    m.scanning = scanning, m.scanned = scanned, m.found = found;
    const fpv::Channel *ch = mhz > 0 ? fpv::channel_at(static_cast<int>(std::lround(mhz)), s.band) : nullptr;
    o.card = ch ? ch->name() : "";
    std::vector<fpv::Figure> left, right;
    if (ch)
      left.push_back({ch->name()});
    if (mhz > 0) {
      std::snprintf(b, sizeof b, mhz == std::floor(mhz) ? "%.0f MHz" : "%.1f MHz", mhz);
      left.push_back({b});
    }
    const std::vector<float> shares = pic.shares();
    float lock = -1;
    bool pal = true;
    std::string lost;
    // Each adapter: its row in the Signal tab (its figures, its job) and its figure on the picture's right
    const auto elrs_words = [&](fpv::Adapter &a) {
      return "ExpressLRS: " + std::to_string(links.channels()) + " of the 80 channels heard, " + std::to_string(a.lost_banks()) +
             " banks dropped";
    };
    const bool merged = watching().size() > 1;
    const auto video = [&](fpv::Adapter &a, const std::string &name, size_t slot) {
      const kp::DecoderStats st = a.stats();
      const float db = a.picture_db();
      std::snprintf(b, sizeof b, "%s, sync S/N %.0f dB, lines %.0f dB, %.0f%% locked, %llu banks dropped",
                    st.acquiring ? "searching" : st.colour ? "colour" : "black and white", st.sync_snr, std::isnan(db) ? 0.f : db,
                    100 * st.lock_recent, static_cast<unsigned long long>(a.lost_banks()));
      if (a.lost()) {
        right.push_back({name + " lost", 2});
        lost = name;
      } else if (st.acquiring || scanning || mhz <= 0) {
        right.push_back({name + " searching", 1});
      } else {
        if (st.lock_recent > lock)
          lock = st.lock_recent, pal = st.line_us > 63.8;
        // (numbers at fixed widths, so that nothing on the OSD moves as they change)
        char f[64];
        if (std::isnan(db))
          std::snprintf(f, sizeof f, "%s  - dB", name.c_str());
        else
          std::snprintf(f, sizeof f, "%s %2d dB", name.c_str(), std::clamp(static_cast<int>(std::lround(db)), 0, 99));
        std::string fig = f;
        if (merged && slot < shares.size()) {
          std::snprintf(f, sizeof f, "  %3d%%", static_cast<int>(std::lround(100 * shares[slot])));
          fig += f;
        }
        right.push_back({fig, std::isnan(db) ? 0 : db < 7 ? 2 : db < 10 ? 1 : 0});
      }
      return std::string(b);
    };
    using Kind = fpv::AdapterRow::Kind;
    for (size_t i = 0; i < adapters.size(); i++) {
      const std::string name = "RX" + std::to_string(i + 1);
      m.adapters.push_back({i == 1 ? Kind::Second : Kind::First, name + " \xc2\xb7 " + adapters[i]->describe(),
                            takes(i) ? elrs_words(*adapters[i]) : video(*adapters[i], name, i)});
    }
    if (!mt_name.empty()) { // the MediaTek card: its job, and its mode
      if (mt_settle() && mt_mode.state() == fpv::MtMode::State::Done) // (failed: tried again when the job is set again)
        actions.jobs();
      fpv::AdapterRow r{Kind::Mt, mt_name + (mt_pid ? "" : " \xc2\xb7 Wi-Fi mode"), ""};
      if (mt_mode.state() == fpv::MtMode::State::Running)
        r.detail = mt_mode.to_sdr() ? "Switching it to SDR mode ..." : "Switching it back to Wi-Fi ...";
      else if (mt_mode.state() == fpv::MtMode::State::Failed) {
        r.detail = std::string(mt_mode.to_sdr() ? "It did not switch to SDR mode: " : "It did not switch back to Wi-Fi: ") + mt_mode.message();
        if (fpv::mt_card().empty())
          r.detail = "It has no driver now, so no Wi-Fi: " + std::string(kMtBack) + ". (" + mt_mode.message() + ")";
      }
      else if (!mt_error.empty())
        r.detail = "It did not open: " + mt_error;
      else if (!mt_pid)
        r.detail = "The PC's Wi-Fi. Picture or ELRS switches it to SDR mode (no Wi-Fi or Bluetooth until Off again, or "
                   "fpvNOW ends); needs root or passwordless sudo";
      else if (!mt_rx)
        r.detail = mt_ours ? "In SDR mode, not used here" : "In SDR mode, by another program; not used here";
      else if (mt_job == fpv::Job::Elrs)
        r.detail = elrs_words(*mt_rx) + " (80 MS/s: the whole band)";
      else
        r.detail = video(*mt_rx, "MT", static_cast<size_t>(mt_slot));
      m.adapters.push_back(r);
    }
    if (!adapters.empty())
      m.gain_max = std::max(1, adapters[0]->gain_max());
    // ExpressLRS: who listens, the links heard, and the chosen one's figures (none chosen: the one heard best)
    m.elrs_tab = replay.empty() && (adapters.size() >= 2 || !mt_name.empty());
    if (rx2_elrs)
      m.elrs_note = "RX2 listens at 40 MS/s: the middle half of the band, so about half of each link's packets.";
    else if (mt_job == fpv::Job::Elrs)
      m.elrs_note = "The " + mt_name + " listens at 80 MS/s: the whole band.";
    else
      m.elrs_note = "No adapter listens for ExpressLRS: give one the ELRS job in Signal.";
    const std::vector<fpv::ElrsLink> ls = elrs_listening() ? links.list() : std::vector<fpv::ElrsLink>{};
    if (elrs_listening())
      m.elrs_note += ls.empty()       ? " Looking for links ..."
                     : s.ground_osd ? " A click on a link puts its figures and sticks on the picture"
                                    : " A click on a link picks it for the Ground OSD, which is off (View)";
    // the binding phrase: its link is "yours", and put on the picture when it is found (or the phrase is typed)
    const fpv::ElrsLink *mine = nullptr;
    if (!s.phrase.empty())
      for (const fpv::ElrsLink &l : ls)
        if (studio::elrs::seed_matches(l.id, s.phrase))
          mine = &l;
    if (mine && mine->id != mine_was && s.elrs_link != mine->id) {
      s.elrs_link = mine->id;
      s.save();
    }
    mine_was = mine ? mine->id : -1;
    if (s.phrase.empty())
      m.phrase_note = "Marks your own link \"yours\" and picks it for the Ground OSD once found. Kept until fpvNOW ends, never saved";
    else if (mine)
      m.phrase_note = "It matches the " + std::to_string(mine->rate) + " Hz link, marked \"yours\"";
    else
      m.phrase_note = "It marks your link \"yours\" once that is found";
    if (elrs_listening()) {
      const fpv::ElrsLink *pick = nullptr;
      for (const fpv::ElrsLink &l : ls)
        if (s.elrs_link >= 0 ? l.id == s.elrs_link : !l.lost && (!pick || l.seen > pick->seen))
          pick = &l;
      for (const fpv::ElrsLink &l : ls) {
        std::snprintf(b, sizeof b, "Link %04X \xc2\xb7 %d Hz%s", l.id, l.rate, &l == mine ? " \xc2\xb7 yours" : "");
        std::string d;
        if (l.lost) {
          d = "Not heard for a while";
        } else {
          d = "Heard " + std::to_string(l.seen) + "% of its packets";
          if (!std::isnan(l.db))
            d += ", " + std::to_string(static_cast<int>(std::lround(l.db))) + " dB";
          if (l.heard)
            d += " \xc2\xb7 its receiver: " + std::to_string(l.dbm) + " dBm, LQ " + std::to_string(l.lq) + "%";
          if (l.battery) {
            char v[24];
            std::snprintf(v, sizeof v, " \xc2\xb7 %.1f V", l.volts);
            d += v;
          }
          if (!l.mode.empty())
            d += " \xc2\xb7 " + l.mode;
        }
        m.elrs.push_back({l.id, b, d, &l == pick});
      }
      if (pick) {
        std::snprintf(b, sizeof b, "ELRS %d Hz", pick->rate);
        o.osd.push_back(pick->lost ? fpv::Figure{"ELRS lost", 2} : fpv::Figure{b});
        if (!pick->lost) {
          if (pick->heard) {
            std::snprintf(b, sizeof b, "%s%3d%% %s%4d dBm", fpv::osd::kLq.c_str(), pick->lq, fpv::osd::kRssi.c_str(), pick->dbm);
            o.osd.push_back({b, pick->lq < 70 ? 2 : pick->lq < 90 ? 1 : 0});
          } else {
            std::snprintf(b, sizeof b, "Heard %3d%%", pick->seen);
            o.osd.push_back({b});
          }
          if (pick->battery) {
            std::snprintf(b, sizeof b, pick->percent > 0 ? "%4.1f%s %3d%%" : "%4.1f%s", pick->volts, fpv::osd::kVolt.c_str(), pick->percent);
            o.osd.push_back({fpv::osd::battery(pick->percent) + b});
          }
          if (!pick->mode.empty())
            o.osd.push_back({pick->mode});
          if (pick->arm >= 0)
            o.osd.push_back(pick->arm ? fpv::Figure{"Armed", 1} : fpv::Figure{"Disarmed"});
          if (pick->sticks[0] >= 0)
            std::copy(pick->sticks, pick->sticks + 4, o.sticks.begin());
        }
      } else if (s.elrs_link >= 0) {
        std::snprintf(b, sizeof b, "ELRS %04X not heard", s.elrs_link);
        o.osd.push_back({b, 1});
      }
    }
    std::string latency;
    if (lock >= 0) {
      left.push_back({pal ? "PAL" : "NTSC"});
      if (!recent.empty()) {
        std::vector<double> v(recent.begin(), recent.end());
        std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end());
        const double ms = 1e3 * v[v.size() / 2];
        std::snprintf(b, sizeof b, "Latency %.1f ms", ms);
        latency = b;
        std::snprintf(b, sizeof b, "Latency %4.1f ms", std::min(ms, 99.9));
        left.push_back({b, ms > 30 ? 1 : 0});
      }
      std::snprintf(b, sizeof b, "Lock %3d%%", static_cast<int>(std::lround(100 * lock)));
      right.push_back({b, lock < 0.7f ? 2 : lock < 0.9f ? 1 : 0});
      m.tone = fpv::MenuState::Tone::Locked;
    } else {
      recent.clear();
      m.tone = fpv::MenuState::Tone::Searching;
      if (scanning) {
        o.status = "Scanning: looking for video on every channel";
        m.headline = "Scanning";
      } else if (mhz <= 0) {
        o.status = "Pick a channel, or scan: click the picture";
        m.headline = "No channel";
        m.tone = fpv::MenuState::Tone::Idle;
      } else {
        std::snprintf(b, sizeof b, "Searching on %s%.0f MHz", ch ? (ch->name() + ", ").c_str() : "", mhz);
        o.status = b;
        m.headline = "Searching";
      }
    }
    if (replay.empty()) {
      if (s.gain_auto) { // (with each 8812BU's on the picture as steered now: "Gain auto 15 dB", "Gain auto 15/30 dB")
        std::string figs;
        for (fpv::Adapter *a : watching())
          if (const int g = a->gain_now(); g >= 0) {
            std::snprintf(b, sizeof b, "%s%2d", figs.empty() ? " " : "/", g);
            figs += b;
          }
        right.push_back({"Gain auto" + (figs.empty() ? "" : figs + " dB")});
      } else {
        std::snprintf(b, sizeof b, "Gain %2d dB", s.gain_db);
        right.push_back({b});
      }
    }
    if (!lost.empty())
      o.status = lost + " is gone: check its cable";
    m.detail = o.status.empty() ? "Watching " + (ch ? ch->name() + ", " : std::string()) + std::to_string(static_cast<int>(std::lround(mhz))) + " MHz" +
                                      (latency.empty() ? "" : ", " + latency)
                                : o.status;
    // the full-screen figures as View sets them: the receiver's all, the essentials, or none; the Ground OSD on or off
    if (s.info == fpv::Info::Full) {
      o.left = std::move(left), o.right = std::move(right);
    } else if (s.info == fpv::Info::Minimal) {
      if (!left.empty())
        o.left.push_back(left.front());
      for (const fpv::Figure &f : right)
        if (f.text.rfind("RX", 0) == 0 || f.text.rfind("MT", 0) == 0)
          o.right.push_back(f);
    }
    if (!s.ground_osd)
      o.osd.clear(), o.sticks = {-1, -1, -1, -1};
    return o;
  };
  try {
    fpv::Window win(s, actions, fullscreen);
    if (menu_tab >= 0)
      win.show_menu(menu_tab);
    if (scan_first)
      actions.scan();
    actions.jobs(); // (as they were left)
    std::fprintf(stderr, "window: %s\n", win.describe().c_str());
    // (the decoders' threads ask the same for themselves)
    std::fprintf(stderr, "priority: %s (decoders and window)\n", fpv::raise_priority());
    const double t0 = fpv::now_s();
    double next_status = t0 + 1, next_gain = t0 + 1;
    const bool presents = win.presentation_times();
    win.run(
        pic.fd(), [&](fpv::Field &f) { return pic.take(f); },
        [&] {
          const double now = fpv::now_s();
          if (now > next_gain) {
            next_gain = now + 1;
            reconnect();
            for (auto &a : adapters)
              if (s.gain_auto)
                a->steer_gain();
          }
          if (now > next_status) {
            next_status = now + 5;
            for (size_t i = 0; i < adapters.size(); i++) {
              const kp::DecoderStats st = adapters[i]->stats();
              std::fprintf(stderr, "%5.1f s adapter %zu: %s; %s, sync S/N %.1f\n", now - t0, i, adapters[i]->status().c_str(),
                           adapters[i]->lost() ? "gone" : st.acquiring ? "searching" : "locked", st.sync_snr);
            }
            if (elrs_listening()) {
              std::fprintf(stderr, "%5.1f s ELRS: %d channels in the span\n", now - t0, links.channels());
              for (const fpv::ElrsLink &l : links.list())
                std::fprintf(stderr, "  link %04X %d Hz: seen %d%%, %.0f dB%s; sticks %d %d %d %d, arm %d; receiver %s %d dBm LQ %d; %.1f V; mode '%s'\n", l.id,
                             l.rate, l.seen, l.db, l.lost ? ", LOST" : "", l.sticks[0], l.sticks[1], l.sticks[2], l.sticks[3], l.arm,
                             l.heard ? "heard" : "-", l.dbm, l.lq, l.volts, l.mode.c_str());
            }
          }
          return g_stop.load() || (seconds > 0 && now > t0 + seconds);
        },
        [&](const fpv::Shown &s) {
          if (s.t_first < t0 + 2) // (the first 2 s: the decoders find the picture)
            return;
          if (csv && (s.t_presented >= 0 || !presents)) // (the compositor's records; with none to come, the swaps')
            std::fprintf(csv, "%llu,%.6f,%.6f,%.6f,%.6f,%.6f,%d,%d\n", static_cast<unsigned long long>(s.seq), s.t_first, s.t_last,
                         s.t_decoded, s.t_swapped, s.t_presented, s.vsync, s.zero_copy);
          if (s.t_presented < 0) { // just swapped: decoded and handed to the compositor
            drawn++;
            if (last_seq && s.seq > last_seq + 1)
              skipped += s.seq - last_seq - 1;
            last_seq = s.seq;
            decode.add(s.t_decoded - s.t_last);
            swap.add(s.t_swapped - s.t_last);
            return;
          }
          if (s.t_presented == 0) {
            discarded++;
            return;
          }
          shown++;
          glass.add(s.t_presented - s.t_last);
          top.add(s.t_presented - s.t_first);
          recent.push_back(s.t_presented - s.t_last);
          if (recent.size() > 50)
            recent.pop_front();
        },
        overlay);
  } catch (const std::exception &e) {
    std::fprintf(stderr, "window: %s\n", e.what());
    code = 1;
  }
  g_stop = true; // (an adapter being opened again: its waits end)
  if (back.valid())
    back.wait();
  if (csv)
    std::fclose(csv);
  std::fprintf(stderr, "%s %llu, drawn %llu (after the first 2 s), %llu never drawn (a newer one came first; strips: folded into one draw); the compositor: %llu on the screen, %llu discarded\n",
               strips_now() ? "strips" : "fields", static_cast<unsigned long long>(pic.fields()), static_cast<unsigned long long>(drawn),
               static_cast<unsigned long long>(skipped), static_cast<unsigned long long>(shown), static_cast<unsigned long long>(discarded));
  std::fprintf(stderr, "from its newest line captured:  decoded   %s\n", decode.ms().c_str());
  std::fprintf(stderr, "                                swapped   %s\n", swap.ms().c_str());
  std::fprintf(stderr, "                                on screen %s\n", glass.ms().c_str());
  std::fprintf(stderr, "from its first line captured:   on screen %s\n", top.ms().c_str());
  for (size_t i = 0; i < adapters.size(); i++) {
    const kp::DecoderStats st = adapters[i]->stats();
    std::fprintf(stderr, "adapter %zu: %s, %s, %.0f %% of lines locked, banks dropped by us %llu\n", i,
                 adapters[i]->lost() ? "gone" : st.acquiring ? "searching" : "locked", st.colour ? "colour" : "no colour", 100 * st.lock_recent,
                 static_cast<unsigned long long>(adapters[i]->lost_banks()));
  }
  mt_rx.reset();
  mt_mode.wait(); // (a switch under way: its end)
  mt_settle();
  if (mt_ours) { // back to Wi-Fi
    mt_mode.start(false);
    mt_mode.wait();
    if (mt_mode.state() == fpv::MtMode::State::Failed)
      std::fprintf(stderr, "%s did not switch back to Wi-Fi: %s\n", mt_name.c_str(), mt_mode.message().c_str());
  }
  if (!mt_name.empty() && fpv::mt_card().empty())
    std::fprintf(stderr, "%s has no driver now, so no Wi-Fi: %s\n", mt_name.c_str(), kMtBack);
  adapters.clear();
  return code;
}
