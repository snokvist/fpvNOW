// SPDX-License-Identifier: GPL-2.0-only
// fpvNOW: a low-latency analog FPV viewer. One or two RTL8812BUs on an analog transmitter, the picture in a Wayland window,
// and how long each field took from the adapter to the screen.
//   fpvnow [--mhz 5806] [--adapters 1|2] [--gain 20] [--vsync] [--window] [--menu channel|view|picture|signal] [--scan] [--seconds S] [--log FILE.csv]
#include <libusb.h>

#include <algorithm>
#include <atomic>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

#include "decode.h"
#include "session.h"
#include "window.h"

namespace {

std::atomic<bool> g_stop{false};

// The buses the 8812BUs are on (one adapter a bus here; wifi-sdr's open picks it by bus)
std::vector<int> adapter_buses() {
  std::vector<int> buses;
  libusb_context *ctx = nullptr;
  if (libusb_init(&ctx) != 0)
    return buses;
  libusb_device **list = nullptr;
  const ssize_t n = libusb_get_device_list(ctx, &list);
  for (ssize_t i = 0; i < n; i++) {
    libusb_device_descriptor d;
    if (libusb_get_device_descriptor(list[i], &d) == 0 && wsdr::realtek_pid(d.idVendor, d.idProduct) == wsdr::kPid8812bu)
      buses.push_back(libusb_get_bus_number(list[i]));
  }
  libusb_free_device_list(list, 1);
  libusb_exit(ctx);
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
    else if (a == "--fullscreen") fullscreen = true;
    else if (a == "--window") fullscreen = false;
    else if (a == "--scan") scan_first = true; // start with a scan
    else if (a == "--menu") { // start with the menu open on a tab
      const std::string tab = next();
      menu_tab = tab == "view" ? 1 : tab == "picture" ? 2 : tab == "signal" ? 3 : 0;
    }
    else {
      std::fprintf(stderr, "usage: fpvnow [--mhz 5806] [--adapters 1|2] [--gain 20] [--vsync] [--window] [--menu channel|view|picture|signal] [--scan] [--seconds S] [--log FILE.csv] [--replay PREFIX]...\n");
      return 2;
    }
  }
  std::signal(SIGINT, [](int) { g_stop = true; });
  std::signal(SIGTERM, [](int) { g_stop = true; });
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
  // Without Vsync one adapter's picture goes up in strips, as it is decoded (the merge takes whole fields)
  const auto strips_now = [&] { return want == 1 && !s.vsync; };
  const auto picture_opts = [&] {
    return kp::PictureOpts{.comb = s.comb, .smooth_lines = s.smooth_lines, .strips = strips_now(), .hold_torn = s.hold_torn};
  };
  fpv::Picture pic(want, strips_now());
  std::vector<std::unique_ptr<fpv::Adapter>> adapters;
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
      adapters.push_back(std::make_unique<fpv::Adapter>(i, buses[i], mhz * 1e6, s.gain_auto, s.gain_db, picture_opts(), pic));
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
    for (auto &a : adapters)
      a->tune(mhz * 1e6);
  };
  fpv::MenuActions actions;
  actions.tune = tune;
  actions.scan = [&] {
    scanning = true;
    adapters[0]->scan();
    for (size_t i = 1; i < adapters.size(); i++)
      adapters[i]->park();
  };
  actions.picture = [&] {
    pic.set_strips(strips_now());
    for (auto &a : adapters)
      a->set_picture(picture_opts());
  };
  actions.gain = [&] {
    for (auto &a : adapters)
      a->set_gain(s.gain_auto, s.gain_db);
  };
  // A scan over: the channel watched before if it saw video there, else the strongest it saw; nothing seen, the one
  // watched before all the same (fpvDROID's finish_scan)
  const auto scan_over = [&](const fpv::Adapter::ScanState &st) {
    scanned = true;
    found.clear();
    const fpv::Scanner::Found *best = nullptr, *before = nullptr;
    // less a strong VTX's copy: a signal within 15 MHz of one at least 2 dB stronger, but for the channel watched
    // (fpvDROID's Pilots: a strong analog VTX shows one beside itself), weighed strongest first
    std::vector<fpv::Scanner::Found> sorted = st.found, kept;
    std::sort(sorted.begin(), sorted.end(), [](const auto &x, const auto &y) { return x.snr_db > y.snr_db; });
    for (const auto &f : sorted) {
      const bool watched = s.channel_mhz > 0 && std::abs(f.mhz - s.channel_mhz) < 4;
      if (watched || std::none_of(kept.begin(), kept.end(), [&](const auto &k) { return std::abs(k.mhz - f.mhz) < 15 && k.snr_db >= f.snr_db + 2; }))
        kept.push_back(f);
      else
        std::fprintf(stderr, "scan: %.1f MHz taken as a copy of a stronger VTX\n", f.mhz);
    }
    std::sort(kept.begin(), kept.end(), [](const auto &x, const auto &y) { return x.mhz < y.mhz; });
    for (const auto &f : kept) {
      const fpv::Channel *ch = fpv::channel_at(static_cast<int>(std::lround(f.mhz)), s.band);
      found.push_back({f.mhz, ch ? ch->name() : "", f.snr_db, f.std});
      if (!best || f.snr_db > best->snr_db)
        best = &f;
      if (s.channel_mhz > 0 && std::abs(f.mhz - s.channel_mhz) < 4)
        before = &f;
    }
    if (const fpv::Scanner::Found *pick = before ? before : best) {
      const fpv::Channel *ch = fpv::channel_at(static_cast<int>(std::lround(pick->mhz)), s.band);
      s.channel_mhz = ch ? ch->mhz : static_cast<int>(std::lround(pick->mhz));
      if (ch)
        s.band = ch->band;
      s.save();
    }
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
      else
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
    bool pal = true, any_lost = false;
    std::string lost;
    for (size_t i = 0; i < adapters.size(); i++) {
      const kp::DecoderStats st = adapters[i]->stats();
      const std::string name = "RX" + std::to_string(i + 1);
      const float db = adapters[i]->picture_db();
      std::snprintf(b, sizeof b, "%s: %s, %s, sync S/N %.0f dB, lines %.0f dB, %.0f%% locked, %llu banks dropped", name.c_str(),
                    adapters[i]->describe().c_str(), st.acquiring ? "searching" : st.colour ? "colour" : "black and white",
                    st.sync_snr, std::isnan(db) ? 0.f : db, 100 * st.lock_recent, static_cast<unsigned long long>(adapters[i]->lost_banks()));
      m.stats.push_back(b);
      if (adapters[i]->lost()) {
        right.push_back({name + " lost", 2});
        lost = name, any_lost = true;
        continue;
      }
      if (st.acquiring || scanning || mhz <= 0) {
        right.push_back({name + " searching", 1});
        continue;
      }
      if (st.lock_recent > lock)
        lock = st.lock_recent, pal = st.line_us > 63.8;
      std::string f = name + (std::isnan(db) ? std::string(" -") : " " + std::to_string(static_cast<int>(std::lround(db))) + " dB");
      if (adapters.size() > 1 && i < shares.size())
        f += "  " + std::to_string(static_cast<int>(std::lround(100 * shares[i]))) + "%";
      right.push_back({f, std::isnan(db) ? 0 : db < 7 ? 2 : db < 10 ? 1 : 0});
    }
    if (!adapters.empty())
      m.gain_max = std::max(1, adapters[0]->gain_max());
    std::string latency;
    if (lock >= 0) {
      left.push_back({pal ? "PAL" : "NTSC"});
      if (!recent.empty()) {
        std::vector<double> v(recent.begin(), recent.end());
        std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end());
        std::snprintf(b, sizeof b, "Latency %.1f ms", 1e3 * v[v.size() / 2]);
        latency = b;
        left.push_back({b, v[v.size() / 2] > 0.03 ? 1 : 0});
      }
      right.push_back({"Lock " + std::to_string(static_cast<int>(std::lround(100 * lock))) + "%", lock < 0.7f ? 2 : lock < 0.9f ? 1 : 0});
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
      if (s.gain_auto)
        right.push_back({"Gain auto"});
      else
        right.push_back({"Gain " + std::to_string(s.gain_db) + " dB"});
    }
    if (any_lost)
      o.status = lost + " is gone: check its cable";
    m.detail = o.status.empty() ? "Watching " + (ch ? ch->name() + ", " : std::string()) + std::to_string(static_cast<int>(std::lround(mhz))) + " MHz" +
                                      (latency.empty() ? "" : ", " + latency)
                                : o.status;
    // the full-screen figures as View sets them: all, the essentials, or none
    if (s.info == fpv::Info::Full) {
      o.left = std::move(left), o.right = std::move(right);
    } else if (s.info == fpv::Info::Minimal) {
      if (!left.empty())
        o.left.push_back(left.front());
      for (const fpv::Figure &f : right)
        if (f.text.rfind("RX", 0) == 0)
          o.right.push_back(f);
    }
    return o;
  };
  try {
    fpv::Window win(s, actions, fullscreen);
    if (menu_tab >= 0)
      win.show_menu(menu_tab);
    if (scan_first)
      actions.scan();
    std::fprintf(stderr, "window: %s\n", win.describe().c_str());
    // (the decoders' threads ask the same for themselves)
    std::fprintf(stderr, "priority: %s (decoders and window)\n", fpv::raise_priority());
    const double t0 = fpv::now_s();
    double next_status = t0 + 1;
    win.run(
        pic.fd(), [&](fpv::Field &f) { return pic.take(f); },
        [&] {
          const double now = fpv::now_s();
          if (now > next_status) {
            next_status = now + 5;
            for (size_t i = 0; i < adapters.size(); i++) {
              const kp::DecoderStats st = adapters[i]->stats();
              std::fprintf(stderr, "%5.1f s adapter %zu: %s; %s, sync S/N %.1f\n", now - t0, i, adapters[i]->status().c_str(),
                           st.acquiring ? "searching" : "locked", st.sync_snr);
            }
          }
          return g_stop.load() || (seconds > 0 && now > t0 + seconds);
        },
        [&](const fpv::Shown &s) {
          if (s.t_first < t0 + 2) // (the first 2 s: the decoders find the picture)
            return;
          if (s.t_presented < 0) { // just swapped: decoded and handed to the compositor
            drawn++;
            if (last_seq && s.seq > last_seq + 1)
              skipped += s.seq - last_seq - 1;
            last_seq = s.seq;
            decode.add(s.t_decoded - s.t_last);
            swap.add(s.t_swapped - s.t_last);
            return;
          }
          if (csv)
            std::fprintf(csv, "%llu,%.6f,%.6f,%.6f,%.6f,%.6f,%d,%d\n", static_cast<unsigned long long>(s.seq), s.t_first, s.t_last,
                         s.t_decoded, s.t_swapped, s.t_presented, s.vsync, s.zero_copy);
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
        [&] { return overlay(); });
  } catch (const std::exception &e) {
    std::fprintf(stderr, "window: %s\n", e.what());
    code = 1;
  }
  if (csv)
    std::fclose(csv);
  std::fprintf(stderr, "%s %llu, drawn %llu (after the first 2 s), %llu never drawn (a newer one came first); the compositor: %llu on the screen, %llu discarded\n",
               strips_now() ? "strips decoded" : "fields merged", static_cast<unsigned long long>(pic.fields()), static_cast<unsigned long long>(drawn),
               static_cast<unsigned long long>(skipped), static_cast<unsigned long long>(shown), static_cast<unsigned long long>(discarded));
  std::fprintf(stderr, "from its newest line captured:  decoded   %s\n", decode.ms().c_str());
  std::fprintf(stderr, "                                swapped   %s\n", swap.ms().c_str());
  std::fprintf(stderr, "                                on screen %s\n", glass.ms().c_str());
  std::fprintf(stderr, "from its first line captured:   on screen %s\n", top.ms().c_str());
  for (size_t i = 0; i < adapters.size(); i++) {
    const kp::DecoderStats st = adapters[i]->stats();
    std::fprintf(stderr, "adapter %zu: %s, %s, %.0f %% of lines locked, banks dropped by us %llu\n", i,
                 st.acquiring ? "searching" : "locked", st.colour ? "colour" : "no colour", 100 * st.lock_recent,
                 static_cast<unsigned long long>(adapters[i]->lost_banks()));
  }
  adapters.clear();
  return code;
}
