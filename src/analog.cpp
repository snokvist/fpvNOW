// SPDX-License-Identifier: GPL-2.0-only
#include "analog.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <future>
#include <memory>

#include "card.h"
#include "decode.h"
#include "elrs_listener.h"
#include "elrs_view.h"
#include "recorder.h"
#include "session.h"
#include "sound.h"
#include "timing.h"
#include "usb_adapters.h"

namespace fpv {
std::string run_analog(Window &win, Settings &s, Sound &sound, Recorder &recorder, Card *card, UartSticks &uart, Air &air, const AnalogOptions &o, double seconds, const std::string &log, std::atomic<bool> &stop) {
  double mhz = o.mhz > 0 ? o.mhz : s.channel_mhz; // (what is watched; a recording's own may be off the channel)
  int want = o.adapters;
  const std::vector<std::string> &replay = o.replay;
  if (!replay.empty())
    want = static_cast<int>(replay.size());
  // The computer's own card: a slot of its own in the picture, used while its job is the picture. Taken from Wi-Fi for a
  // job, and given back when its job is Off again (card.h)
  if (!replay.empty())
    card = nullptr;
  const std::vector<Plugged> there = replay.empty() && !o.sim ? analog_adapters({}, stop) : std::vector<Plugged>{};
  if (replay.empty() && there.empty() && !card) {
    return "No RTL8812BU or MT7921AU found: plug one in";
  }
  if (replay.empty()) // (fewer than asked for: those there are)
    want = std::min(want, static_cast<int>(there.size()));
  const int card_slot = want;
  // (the picture and the links before the adapters that feed them: those go first)
  Picture pic(want + (card ? 1 : 0), !s.vsync, recorder, sound);
  pic.set_sound_trap(s.sound_trap);
  // (not in Sim: the game plays its own, and a small board's output takes one program at a time; Analog's would stay open)
  const auto sound_on = [&] { sound.set(s.sound && !o.sim ? Sound::Of::Analog : Sound::Of::Off); };
  sound_on();
  ElrsView elrs(uart, air); // ExpressLRS: the second 8812BU's job, or the card's
  elrs.links.channels_to = o.sticks;
  bool rx2_elrs = false;
  // An RTL8812CU is there: RX2's ExpressLRS is its job, and the 8812BUs stay on the picture, also when it goes away while it has the job (a loose
  // cable is not to cost the picture an adapter). Looked for when something on USB changes. One that may not be opened: as if it were not there
  Listener listener(sound, recorder, elrs.links);
  std::string usb_was = replay.empty() ? usb_devices() : "";
  bool cu_there = false, cu_shut = false;
  bool usb_elrs = false; // Sim: one on USB that can listen is there
  double usb_at = steady_s(); // (changed last)
  const auto look_for_cu = [&] {
    const std::vector<Plugged> v = plugged_8812cus(true);
    cu_there = std::any_of(v.begin(), v.end(), [](const Plugged &p) { return p.can_open; }), cu_shut = !cu_there && !v.empty();
  };
  const auto look_for_any = [&] {
    std::vector<Plugged> v = plugged_8812cus(true), bu = plugged_8812bus(true);
    v.insert(v.end(), bu.begin(), bu.end());
    usb_elrs = std::any_of(v.begin(), v.end(), [](const Plugged &p) { return p.can_open; });
  };
  if (o.sim)
    look_for_any();
  else if (replay.empty())
    look_for_cu();
  bool has_cu = cu_there;
  const auto cu_elrs = [&] { return has_cu && s.rx2 == Job::Elrs; };
  std::unique_ptr<Adapter> card_rx; // (open while it has a job)
  Job card_job = Job::Off;
  std::string card_error;
  std::string card_failed;            // it stopped, and why it did not open again
  double card_lost = 0, card_wait = 1; // ... since when; how long it is left then
  int card_vain = 0;                   // so often in a row it was opened again and gave nothing
  std::atomic<bool> card_ends{false};  // it is not to be opened again: a try under way only closes it
  std::future<std::string> card_back;  // it is being opened again: why that failed, "" if it did not (restart_card)
  std::vector<std::unique_ptr<Adapter>> adapters; // those on USB (none: the card alone)
  const auto takes = [&](size_t i) { return rx2_elrs && i == 1; }; // (8812BU i: on ExpressLRS)
  const auto watching = [&] { // the adapters on the picture
    std::vector<Adapter *> v;
    for (size_t i = 0; i < adapters.size(); i++)
      if (!takes(i))
        v.push_back(adapters[i].get());
    if (card_rx && card_job == Job::Picture)
      v.push_back(card_rx.get());
    return v;
  };
  // Without Vsync the picture goes up in strips, as it is decoded (and merged: kp::FieldMerge::strip)
  const auto layer_now = [&] { return s.fine_lines && s.smooth_lines ? nullptr : win.layer(); }; // (Fine lines: the graphics chip's work on the picture)
  const auto strips_now = [&] { return layer_now() || (!s.vsync && win.strips()); };
  const auto picture_opts = [&] {
    return kp::PictureOpts{.comb = s.comb, .smooth_lines = s.smooth_lines, .hold_frames = static_cast<uint8_t>(s.hold_frames), .auto_levels = s.auto_levels,
                           .noise_filter = s.noise_filter, .follow_carrier = s.weak_recovery}; // (strips: the Picture's)
  };
  pic.set_strips(strips_now()), pic.set_layer(layer_now());
  double base = 0; // (replays: the latest first bank of them, so that all play from one moment)
  double end = 1e300;
  for (const std::string &r : replay) {
    base = std::max(base, Adapter::first_time(r));
    end = std::min(end, Adapter::last_time(r));
  }
  const double start = now_s() + 0.2;
  for (int i = 0; i < static_cast<int>(replay.size()); i++) {
    adapters.push_back(std::make_unique<Adapter>(i, replay[i], mhz * 1e6, picture_opts(), pic, start, base, end - base));
    std::fprintf(stderr, "adapter %d: %s, played\n", i, replay[i].c_str());
  }
  // Those on USB, as many of those there as wanted, 8812BUs first. One that does not open (another program has it) takes nothing from the
  // others: they go first, and it comes after them, lost until reconnect() has it
  std::vector<Plugged> places;       // each one's (without any: of all there were)
  std::vector<std::string> not_open; // why each did not; "": it did, once
  std::string unopened;              // ... and none of them did
  {
    std::vector<Plugged> failed;
    std::vector<std::string> whys;
    for (const Plugged &p : there) {
      const int i = static_cast<int>(adapters.size());
      if (i == want)
        break;
      try {
        adapters.push_back(std::make_unique<Adapter>(i, p.chip(), &p, mhz * 1e6, s.gain_auto, s.gain_db, picture_opts(), pic));
        places.push_back(p), not_open.emplace_back();
        std::fprintf(stderr, "adapter %d: USB %s, %s\n", i, p.place().c_str(), adapters.back()->describe().c_str());
      } catch (const std::exception &e) {
        failed.push_back(p), whys.push_back(e.what());
        std::fprintf(stderr, "The %s at USB %s did not open: %s\n", p.model.c_str(), p.place().c_str(), e.what());
      }
    }
    if (adapters.empty() && !failed.empty()) {
      unopened = "The " + failed.front().model + " did not open: " + whys.front();
      if (!card)
        return unopened;
      places = failed;
    }
    for (size_t k = 0; k < failed.size() && !adapters.empty() && static_cast<int>(adapters.size()) < want; k++) {
      adapters.push_back(std::make_unique<Adapter>(static_cast<int>(adapters.size()), failed[k].chip(), mhz * 1e6, s.gain_db, picture_opts(), pic));
      places.push_back(failed[k]), not_open.push_back(whys[k]);
    }
  }

  Timing timing(log);
  std::string why;

  // What the menu does: a channel watched by every adapter; a scan by one of them (the others parked), then that
  // channel again; the decoders' switches; the gain
  Adapter *scans = nullptr; // the one that scans (null: no scan runs)
  double scanned_at = 0;    // when the last scan ended (0: none has yet)
  float held = 0;     // the share of lines locked, over some 2 s, as of held_at
  double held_at = 0;
  bool seen = false; // there was a picture on this channel: no page scans by itself any more
  std::vector<Found> found;
  const auto tune = [&] {
    seen = seen && mhz == s.channel_mhz;
    mhz = s.channel_mhz;
    scans = nullptr;
    held = 0;
    for (Adapter *a : watching())
      a->tune(mhz * 1e6);
  };
  MenuActions actions;
  actions.quit = [&] { stop = true; };
  actions.record = [&] { recorder.toggle(s.wide); };
  actions.sound = sound_on;
  actions.tune = tune;
  // The one that scans: the first on the picture, the computer's own card where there is none on USB
  const auto scanner = [&]() -> Adapter * {
    const std::vector<Adapter *> v = watching();
    const auto a = std::find_if(v.begin(), v.end(), [](const Adapter *x) { return !x->lost(); });
    return a == v.end() ? nullptr : *a;
  };
  actions.scan = [&] {
    Adapter *const by = scanner();
    if (!by)
      return;
    scans = by, scanned_at = 0;
    for (Adapter *a : watching())
      if (a != by)
        a->park();
    by->scan();
  };
  // The adapters' jobs as the settings say (the menu's Signal tab): the second 8812BU to ExpressLRS and back; the card
  // the same once it is on, closed when Off
  const auto to_job = [&](Adapter &a, Job job) {
    if (job == Job::Elrs) {
      a.listen_elrs(&elrs.links);
      return;
    }
    a.set_picture(picture_opts()); // (as set meanwhile: the picture's settings reach only the adapters on it)
    if (mhz > 0 && !scans)
      a.tune(mhz * 1e6);
    else
      a.park();
  };
  bool own_due = false;
  const auto own_wants = [&] { // Sim: the computer's own card from Wi-Fi or back to it, once nothing has it open
    if (o.own && own_due && !listener.leaving())
      own_due = false, o.own->want(s.card == Job::Elrs);
  };
  // (one that cannot listen in Analog has the picture there; the setting stays, for Digital and Sim)
  const auto card_wants = [&] { return s.card == Job::Elrs && !card->elrs_in_analog() ? Job::Picture : s.card; };
  actions.jobs = [&] {
    if (o.sim) { // (the radio's: what one source had is free before the other takes it; listen_for_sim goes on)
      listener.leave();
      elrs.links.clear();
      own_due = true, own_wants();
    }
    const bool rx2 = replay.empty() && adapters.size() >= 2 && s.rx2 == Job::Elrs && !has_cu;
    const Job own = card && card->on() ? o.sim ? Job::Picture : card_wants() : Job::Off;
    const bool other = rx2 != rx2_elrs || own != card_job || (listener.on() && !cu_elrs());
    if (!cu_elrs())
      listener.leave(); // (first: its thread adds links)
    if (other)
      elrs.links.clear();
    if (rx2 != rx2_elrs) {
      rx2_elrs = rx2;
      to_job(*adapters[1], rx2 ? Job::Elrs : Job::Picture);
    }
    if (own != card_job) {
      card_error.clear();
      if (own == Job::Off) {
        card_ends = true;
        if (card_back.valid())
          card_back.get(); // (a hung one: seconds)
        card_rx.reset();
        card_ends = false, card_failed.clear(), card_lost = 0, card_wait = 1, card_vain = 0;
        pic.leave(card_slot); // (not waited for)
      } else if (!card_rx) {
        try {
          card_rx = card->open(card_slot, s.gain_db, picture_opts(), pic);
        } catch (const std::exception &e) {
          card_error = e.what();
          std::fprintf(stderr, "%s: %s\n", card->name.c_str(), e.what());
        }
      }
      if (card_rx && own != Job::Off)
        to_job(*card_rx, own);
      card_job = card_rx ? own : Job::Off;
    }
    if (card)
      card->want(s.card != Job::Off);
  };
  // Sim, often: its picture takes no adapter, so any may listen for the radio
  const auto listen_for_sim = [&] {
    if (!s.simulator) // (it is being left: the settings are the other one's)
      return;
    if (listener.left())
      elrs.links.clear(); // (what came in as it was let go)
    if (listener.leaving())
      return;
    if (o.own && o.own->settle())
      own_due = true;
    own_wants();
    if (s.card == Job::Elrs && o.own && o.own->on())
      listener.run(o.own, "", s.gain_db);
    else if (s.rx2 == Job::Elrs)
      listener.run(nullptr, "", s.gain_db);
    else
      listener.leave();
  };
  // The card's stream has given up though the card is there (it hung): opened again as well, on a thread of its own, as to
  // close a hung one takes seconds, and so does each of its tries. Found lost again without a sample: ever later
  const auto restart_card = [&] {
    if (card_back.valid()) {
      if (card_back.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
        return;
      const std::string failed = card_back.get();
      if (failed != card_failed || (failed.empty() && card_vain < 3)) // (said once, then the menu does)
        std::fprintf(stderr, "%s: it had stopped, and %s%s\n", card->name.c_str(), failed.empty() ? "is opened again" : "does not open: ", failed.c_str());
      card_failed = failed, card_lost = 0;
    }
    if (!card_rx || !card_rx->lost() || !card->on()) {
      card_lost = 0;
      return;
    }
    pic.leave(card_slot);
    const double now = steady_s();
    if (card_lost == 0) {
      const bool ran = card_failed.empty() && card_rx->banks() > 0;
      card_vain = ran ? 0 : card_vain + 1;
      card_wait = ran ? 1 : std::min(30., 2 * card_wait);
      card_lost = now;
    }
    if (now >= card_lost + card_wait)
      card_back = std::async(std::launch::async, [a = card_rx.get(), &card_ends]() -> std::string {
        try {
          a->let_go();
          if (!card_ends)
            a->reopen();
          return "";
        } catch (const std::exception &e) {
          return e.what();
        }
      });
  };
  // One on USB that went away (unplugged, or its port off while the PC slept), opened again once it is back, on whatever
  // bus, with the channel, gain and job it had: looked for once a second, on a thread of its own (the switch to USB 3 and
  // the open take seconds; another adapter's picture goes on). One that keeps failing or going away: each try within a
  // minute of its last doubles its wait for the next, 30 s at most. Each lost one in turn, its own
  // place first; what is at another one's place, and did not open for that or waits for its next try, is left to it: another
  // program's, or not to be opened, or that one's own with a loose cable, and no try of this one's. What is anywhere else
  // goes to the first lost one of its kind (an 8812BU, an MT7921AU): the picture comes before ExpressLRS
  std::atomic<bool> ending{false}; // (its waits end)
  struct Try {
    int i = -1; // whose it was; -1: there was nothing to try
    Plugged at{};
    std::string why; // it failed
  };
  std::future<Try> back; // (after what it uses: waited for before that goes)
  struct Tried {
    double at = -1e9, wait = 1;
    std::string why; // the last one's failure (said once)
  };
  std::vector<Tried> tries(adapters.size());
  const auto reconnect = [&] {
    if (!replay.empty()) // (recordings: nowhere on USB, and never lost)
      return;
    if (back.valid()) {
      if (back.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
        return;
      if (const Try t = back.get(); t.i >= 0) {
        const auto i = static_cast<size_t>(t.i);
        const double now = steady_s();
        tries[i].wait = now - tries[i].at < 60 ? std::min(30., 2 * tries[i].wait) : 1;
        tries[i].at = now;
        if (t.why.empty()) {
          for (Plugged &p : places) // (one's place is no other's: each would leave what is there to the other)
            if (p.place() == t.at.place())
              p = {};
          places[i] = t.at;
          std::fprintf(stderr, "adapter %zu: back, USB %s, %s\n", i, places[i].place().c_str(), adapters[i]->describe().c_str());
          not_open[i].clear();
        } else {
          if (tries[i].why != t.why)
            std::fprintf(stderr, "adapter %zu: not open again yet: %s\n", i, t.why.c_str());
          if (!not_open[i].empty())
            not_open[i] = t.why;
        }
        tries[i].why = t.why;
      }
    }
    struct Slot {
      Adapter *a;
      std::string place;
      bool lost, due, failed; // (due: to be tried now; failed: its last try, or it never opened)
      uint16_t chip;
    };
    std::vector<Slot> slots;
    for (size_t i = 0; i < adapters.size(); i++)
      slots.push_back({adapters[i].get(), places[i].place(), adapters[i]->lost(), steady_s() >= tries[i].at + tries[i].wait, !not_open[i].empty() || !tries[i].why.empty(), adapters[i]->pid()});
    for (size_t i = 0; i < slots.size(); i++)
      if (slots[i].lost)
        pic.leave(static_cast<int>(i)); // (what it gave last holds nobody back)
    if (std::none_of(slots.begin(), slots.end(), [](const Slot &x) { return x.lost && x.due; }))
      return;
    back = std::async(std::launch::async, [slots, &ending]() -> Try {
      const std::vector<Plugged> now = plugged_analog(true);
      for (size_t i = 0; i < slots.size(); i++) {
        if (!slots[i].lost || !slots[i].due)
          continue;
        std::vector<std::string> left; // (not one that is gone: it comes back at USB 2, and is awaited there after the switch)
        for (size_t k = 0; k < slots.size(); k++)
          if (k != i && (!slots[k].lost || ((slots[k].failed || !slots[k].due) && std::any_of(now.begin(), now.end(), [&](const Plugged &p) { return p.place() == slots[k].place && p.chip() == slots[k].chip; }))))
            left.push_back(slots[k].place);
        const bool second = std::any_of(slots.begin(), slots.begin() + static_cast<std::ptrdiff_t>(i), [&](const Slot &x) { return x.lost && x.chip == slots[i].chip; });
        for (const Plugged &p : now) // (none of the other kind; one of its kind before it is gone: only its own place)
          if (p.chip() != slots[i].chip || (second && p.place() != slots[i].place))
            left.push_back(p.place());
        if (std::none_of(now.begin(), now.end(), [&](const Plugged &p) { return p.can_open && std::count(left.begin(), left.end(), p.place()) == 0; })) // (or just plugged in, and not to be opened yet)
          continue;
        for (const Slot &x : slots) // (all lost ones: the one that is back may be another's)
          if (x.lost)
            x.a->let_go();
        Try t{.i = static_cast<int>(i), .at = {}, .why = "it did not come back from the switch to USB 3"};
        std::vector<Plugged> there = analog_adapters(left, ending);
        std::erase_if(there, [&](const Plugged &p) { return p.chip() != slots[i].chip; });
        std::stable_partition(there.begin(), there.end(), [&](const Plugged &p) { return p.place() == slots[i].place; });
        for (const Plugged &p : there) { // (one may be another program's)
          if (ending)
            return {};
          try {
            slots[i].a->reopen(p);
            return {.i = t.i, .at = p, .why = ""};
          } catch (const std::exception &e) {
            t.why = e.what();
          }
        }
        return t;
      }
      return {};
    });
  };
  const auto of_decoders = [&] { return std::array<int, 7>{s.comb, s.smooth_lines, s.hold_frames, s.auto_levels, s.noise_filter, s.weak_recovery, strips_now()}; };
  auto decoders_have = of_decoders();
  actions.picture = [&] {
    pic.set_sound_trap(s.sound_trap);
    pic.set_layer(layer_now());
    if (of_decoders() == decoders_have) // (Sound filter, Fine lines: the decoders go on, and keep their lock)
      return;
    decoders_have = of_decoders();
    pic.set_strips(strips_now());
    for (Adapter *a : watching())
      a->set_picture(picture_opts());
  };
  actions.gain = [&] {
    for (auto &a : adapters)
      a->set_gain(s.gain_db);
    if (card_rx)
      card_rx->set_gain(s.gain_db);
    listener.set_gain(s.gain_db);
  };
  // What a scan has found so far, less a strong VTX's copies (a signal within 15 MHz of one at least 2 dB stronger, but for the
  // channel watched: fpvDROID's Pilots). Over: back to the channel watched. A scan changes it only where none was picked
  // yet, to the strongest it saw
  const auto scan_goes = [&](const Adapter::ScanState &st) {
    found.clear();
    const auto watched = [&](double f) { return s.channel_mhz > 0 && std::abs(f - s.channel_mhz) < 4; };
    const Scanner::Found *best = nullptr;
    for (const Scanner::Found &f : st.found) {
      if (!watched(f.mhz) &&
          std::any_of(st.found.begin(), st.found.end(), [&](const auto &k) { return std::abs(k.mhz - f.mhz) < 15 && k.snr_db >= f.snr_db + 2; })) {
        if (st.done)
          std::fprintf(stderr, "scan: %.1f MHz taken as a copy of a stronger VTX\n", f.mhz);
        continue;
      }
      found.push_back({f.mhz, f.snr_db});
      if (!best || f.snr_db > best->snr_db)
        best = &f;
    }
    if (!st.done)
      return;
    scans = nullptr, scanned_at = steady_s();
    if (s.mode() != 0) // (switched meanwhile: the settings are the other one's)
      return;
    if (best && s.channel_mhz <= 0)
      s.watch(best->mhz);
    if (s.channel_mhz > 0)
      tune();
  };

  // The figures, in fpvDROID's words: the channel's on the left (its name, frequency, format, how old the picture is
  // on the screen), the link's on the right (each adapter's lines' S/N and, merged, its share; the lock; the gain);
  // and what the menu shows
  const auto overlay = [&, o_sim = o.sim, own = o.own] {
    Overlay o;
    MenuState &m = o.menu;
    char b[96];
    if (scans) {
      const std::vector<Adapter *> on = watching();
      const bool there = std::count(on.begin(), on.end(), scans) > 0; // (it may have another job now, or be gone)
      const Adapter::ScanState st = there ? scans->scan_state() : Adapter::ScanState{};
      if (there && (st.done || !scans->lost())) {
        scan_goes(st), m.scan_step = st.step, m.scan_steps = st.steps, m.scan_mhz = st.mhz;
      } else { // (no step will come, and none is to once it is back)
        Adapter *const was = std::exchange(scans, nullptr);
        if (s.channel_mhz > 0)
          tune();
        else if (there)
          was->park();
      }
    }
    m.scanning = scans != nullptr, m.found = found, m.scan_age = scanned_at > 0 ? static_cast<int>((steady_s() - scanned_at) / 60) : -1;
    const Channel *ch = mhz > 0 ? channel_at(static_cast<int>(std::lround(mhz)), s.band) : nullptr;
    o.card = ch ? ch->name() : "";
    std::vector<Figure> left, right;
    std::vector<Figure> hud_rx; // (the HUD's: each receiver's, and its bar: empty without a picture)
    std::vector<HudPanel::Bar> hud_bars;
    if (ch)
      left.push_back({ch->name()});
    std::string tuned; // MHz
    if (mhz > 0) {
      std::snprintf(b, sizeof b, mhz == std::floor(mhz) ? "%.0f" : "%.1f", mhz);
      tuned = b;
      left.push_back({tuned + " MHz"});
    }
    const std::vector<float> shares = pic.shares();
    float lock = -1;
    bool pal = true;
    std::string lost;
    // Each adapter: its row in the Signal tab (its figures, its job) and its figure on the picture's right
    const std::vector<Adapter *> on_picture = watching();
    const bool merged = std::count_if(on_picture.begin(), on_picture.end(), [](const Adapter *a) { return !a->lost(); }) > 1;
    const auto without = [&](const std::string &text, int level) { // (a receiver with no picture)
      right.push_back({text, level}), hud_rx.push_back({text, level}), hud_bars.push_back({0, 1});
    };
    const auto stopped = [&]() -> std::string { // the card
      return !card_failed.empty() ? "It stopped, and does not open: " + card_failed
             : card_vain > 2      ? "It stops each time it is started again: set it to Off, then on again"
                                  : "It stopped, and is started again";
    };
    const auto video = [&](Adapter &a, const std::string &name, size_t slot) {
      const kp::DecoderStats st = a.stats();
      const float db = a.picture_db();
      std::snprintf(b, sizeof b, "%s, sync S/N %.0f dB, lines %.0f dB, %.0f%% locked%s",
                    st.acquiring ? "searching" : st.colour ? "colour" : "black and white", st.sync_snr, std::isnan(db) ? 0.f : db,
                    100 * st.lock_recent, a.lost_banks() ? (", " + std::to_string(a.lost_banks()) + " banks dropped").c_str() : "");
      if (slot < not_open.size() && !not_open[slot].empty()) {
        without(name + " not open", 1);
        return "It did not open, and is tried again: " + not_open[slot];
      }
      if (a.lost()) {
        without(name + " lost", 2);
        lost = name + " is gone: check its cable";
        if (card && slot == static_cast<size_t>(card_slot)) {
          lost = card->name + ": " + stopped();
          return stopped();
        }
      } else if (st.acquiring || scans || mhz <= 0) {
        without(name + " searching", 1);
      } else {
        if (st.lock_recent > lock)
          lock = st.lock_recent, pal = st.line_us > 63.8;
        // (numbers at fixed widths, so that nothing on the OSD moves as they change)
        char f[64];
        if (std::isnan(db))
          std::snprintf(f, sizeof f, "%s  - dB", name.c_str());
        else
          std::snprintf(f, sizeof f, "%s %2d dB", name.c_str(), std::clamp(static_cast<int>(std::lround(db)), 0, 99));
        std::string fig = f, hud = name + (std::isnan(db) ? " - dB" : " " + hud_number(std::clamp(static_cast<int>(std::lround(db)), 0, 99), 2) + " dB");
        if (merged && slot < shares.size()) {
          const int share = static_cast<int>(std::lround(100 * shares[slot]));
          std::snprintf(f, sizeof f, "  %3d%%", share);
          fig += f, hud += " " + hud_number(share, 3) + "%";
        }
        right.push_back({fig, std::isnan(db) ? 0 : db < 7 ? 2 : db < 10 ? 1 : 0});
        hud_rx.push_back({hud, right.back().level});
        hud_bars.push_back({std::isnan(db) ? 0 : std::clamp(db / 30, 0.f, 1.f), right.back().level});
      }
      return std::string(b);
    };
    using Kind = AdapterRow::Kind;
    for (size_t i = 0; i < adapters.size(); i++) {
      const std::string name = "RX" + std::to_string(i + 1);
      const bool closed = i < not_open.size() && !not_open[i].empty();
      m.adapters.push_back({i == 1 && !has_cu ? Kind::Second : Kind::First, name + " \xc2\xb7 " + (closed ? adapters[i]->model() : adapters[i]->describe()),
                            takes(i) && !closed ? elrs.adapter_words(adapters[i]->lost_banks()) : video(*adapters[i], name, i)});
    }
    if (has_cu)
      m.adapters.push_back({Kind::Elrs, "RTL8812CU", cu_elrs() ? listener.words(elrs) : "For ELRS only"});
    if (card) { // the card: its job, or its mode
      if (card->settle()) { // (failed: tried again when the job is set again)
        actions.jobs();
      } else if (card_rx && !card->on()) { // (it ended by itself: Off, and its words say why)
        s.card = Job::Off;
        actions.jobs();
      }
      std::string words = card_rx && card->on() ? "" : card->words(); // (receiving here: what it does; its lock comes from video(), so nothing may stand before that)
      if (words.empty())
        words = !card_error.empty() ? "It did not open: " + card_error
                : !card_rx               ? card->idle_words()
                : card_job == Job::Elrs ? card_rx->lost() ? stopped() : elrs.adapter_words(card_rx->lost_banks())
                : card->plain() > 0    ? std::string("Its picture as it is")
                : !card->game().empty() && !card->words().empty() ? card->words()
                                      : video(*card_rx, card->tag, static_cast<size_t>(card_slot));
      if (card_rx && card->plain() > 0)
        lock = 1, pal = card->plain_lines() > 480;
      if (!o_sim)
        m.adapters.push_back({Kind::Card, card->title(), words, false, card->elrs_in_analog()});
    }
    if (o_sim) { // (not shown: what its Radio offers)
      if (own)
        m.adapters.push_back({Kind::Card, own->title(), "", false, own->elrs()});
      if (usb_elrs)
        m.adapters.push_back({Kind::Elrs, "", ""});
    }
    if (!adapters.empty() || card_rx)
      m.gain_max = std::max(1, (adapters.empty() ? card_rx : adapters[0])->gain_max());
    m.can_scan = scanner() != nullptr;
    m.ready = m.can_scan && replay.empty() && !seen;
    m.elrs_tab = replay.empty() && (adapters.size() >= 2 || has_cu || (card && card->elrs_in_analog()));
    if (o_sim) {
      elrs.show(o, s, !listener.on() ? "" : own && s.card == Job::Elrs ? ElrsView::card(*own) : ElrsView::rx2());
      if (!listener.on() && s.card == Job::Elrs)
        m.elrs_note = !own ? "This computer's own Wi-Fi cannot listen" : own->words().empty() ? listener.words(elrs) : own->words();
      else if (!listener.on() && s.rx2 == Job::Elrs)
        m.elrs_note = listener.words(elrs);
    } else {
      elrs.show(o, s, (rx2_elrs && not_open[1].empty()) || (cu_elrs() && listener.on()) ? ElrsView::rx2() : card_job == Job::Elrs ? ElrsView::card(*card) : "");
      if (cu_elrs() && !listener.on() && !s.uart)
        o.menu.elrs_note = listener.deaf(s);
      else if (card && s.card == Job::Elrs && !card->elrs_in_analog() && !s.uart)
        o.menu.elrs_note = "The built-in Wi-Fi has the picture in Analog. It listens in Digital and in Sim";
      else if (card && s.card == Job::Elrs && card_job != Job::Elrs && !s.uart && !card->words().empty())
        o.menu.elrs_note = card->words(); // (being taken from Wi-Fi, or why not)
    }
    std::string latency;
    if (lock >= 0) {
      left.push_back({pal ? "PAL" : "NTSC"});
      if (const double ms = timing.recent_ms(); ms >= 0) {
        std::snprintf(b, sizeof b, "Latency %.1f ms", ms);
        latency = b;
        std::snprintf(b, sizeof b, "Latency %4.1f ms", std::min(ms, 99.9));
        left.push_back({b, ms > 30 ? 1 : 0});
      }
      std::snprintf(b, sizeof b, "Lock %3d%%", static_cast<int>(std::lround(100 * lock)));
      right.push_back({b, lock < 0.7f ? 2 : lock < 0.9f ? 1 : 0});
      m.tone = MenuState::Tone::Locked;
    } else {
      timing.forget_recent();
      m.tone = MenuState::Tone::Searching;
      if (scans) {
        o.status = "Scanning: looking for video on every channel";
        m.headline = "Scanning";
      } else if (adapters.empty() && card_job != Job::Picture) {
        o.status = card && card_wants() == Job::Picture && !card->words().empty() ? card->name + ": " + card->words()
                                                                     : (unopened.empty() ? "No receiver: plug in an RTL8812BU" : unopened) + ", or set the built-in Wi-Fi to Video (Signal)";
        m.headline = "No receiver";
        m.tone = MenuState::Tone::Idle;
      } else if (mhz <= 0) {
        o.status = "Pick a channel, or Update: click the picture";
        m.headline = "No channel";
        m.tone = MenuState::Tone::Idle;
      } else if (o_sim && !card->words().empty()) {
        o.status = card->words();
        m.headline = card->game().empty() ? "No game" : "No picture";
        m.tone = MenuState::Tone::Idle;
      } else if (o_sim) {
        o.status = "No picture from the game";
        m.headline = "No picture";
      } else {
        std::snprintf(b, sizeof b, "Searching on %s%.0f MHz", ch ? (ch->name() + ", ").c_str() : "", mhz);
        o.status = b;
        m.headline = "Searching";
      }
    }
    std::string gain; // (the HUD's)
    if (replay.empty() && !o_sim) { // (its game has none, and no channel to speak of)
      if (s.gain_auto) { // (with each USB adapter's on the picture as steered now: "Gain auto 15 dB", "Gain auto 15/30 dB")
        std::string figs;
        for (Adapter *a : watching())
          if (const int g = a->gain_now(); g >= 0 && !a->lost()) {
            std::snprintf(b, sizeof b, "%s%2d", figs.empty() ? " " : "/", g);
            figs += b, gain += (gain.empty() ? "auto " : "/") + hud_number(g, 2);
          }
        gain = gain.empty() ? "auto" : gain + " dB";
        right.push_back({"Gain auto" + (figs.empty() ? "" : figs + " dB")});
      } else {
        std::snprintf(b, sizeof b, "Gain %2d dB", s.gain_db);
        right.push_back({b}), gain = hud_number(static_cast<int>(s.gain_db), 2) + " dB";
      }
    }
    if (!lost.empty())
      o.status = lost;
    if (o_sim) {
      const std::string game = card->game();
      if (s.simulator) // (not once it is left: this goes on until the menu shows that)
        s.wide = card->wide();
      m.sim_note = !o.status.empty() ? o.status : game + (pal ? " \xc2\xb7 PAL" : " \xc2\xb7 NTSC") + (latency.empty() ? "" : " \xc2\xb7 " + latency);
    }
    m.detail = o_sim ? m.sim_note : o.status.empty() ? "Watching " + (ch ? ch->name() + ", " : std::string()) + std::to_string(static_cast<int>(std::lround(mhz))) + " MHz" +
                                      (latency.empty() ? "" : ", " + latency)
                : mhz <= 0 && !adapters.empty() && !scans ? "Pick a channel, or Update"
                                : o.status;
    // the same for the HUD: the lock large, a bar for each of two receivers
    if (s.info != Info::None && (mhz > 0 || !hud_rx.empty())) {
      HudPanel &h = o.video;
      const bool full = s.info == Info::Full;
      if (full && lock >= 0)
        h.big = {hud_number(static_cast<int>(std::lround(100 * lock)), 3), lock < 0.7f ? 2 : lock < 0.9f ? 1 : 0}, h.unit = "% lock", h.beside = {o_sim ? "SIM" : ch ? ch->name() : tuned + " MHz"};
      else if (mhz > 0)
        h.big = {o_sim ? "SIM" : ch ? ch->name() : tuned}, h.unit = ch || o_sim ? "" : "MHz";
      for (size_t i = 0; i < std::min<size_t>(hud_bars.size(), 2); i++)
        h.bars[i] = hud_bars[i];
      std::vector<Figure> row, last;
      if (full && ch && !o_sim)
        row.push_back({tuned + " MHz"});
      if (full && lock >= 0) {
        row.push_back({pal ? "PAL" : "NTSC"});
        if (const double ms = timing.recent_ms(); ms >= 0) {
          std::snprintf(b, sizeof b, "%.1f", std::min(ms, 99.9));
          row.push_back({hud_number(b, 4) + " ms", ms > 30 ? 1 : 0});
        }
      }
      if (!row.empty())
        h.rows.push_back(row);
      if (hud_rx.size() > 2) // (a third one: beside the gain)
        last.push_back(hud_rx.back()), hud_rx.pop_back();
      if (!hud_rx.empty())
        h.rows.push_back(hud_rx);
      if (full && !gain.empty())
        last.push_back({last.empty() ? "Gain " + gain : gain});
      if (!last.empty())
        h.rows.push_back(last);
    }
    // the full-screen figures as View sets them: the receiver's all, the essentials, or none
    if (s.info == Info::Full) {
      o.left = std::move(left), o.right = std::move(right);
    } else if (s.info == Info::Minimal) {
      if (!left.empty())
        o.left.push_back(left.front());
      for (const Figure &f : right)
        if (f.text.rfind("RX", 0) == 0 || (card && f.text.rfind(card->tag, 0) == 0))
          o.right.push_back(f);
    }
    m.sound = pic.has_sound();
    // A picture, or the scraps of a transmitter beside the channel? (MEASURED with one near by: on its channel 98 % of the lines, two
    // channels off by an MT7922 29 in the middle and up to 34 over 2 s; by an 8812BU 74, which is taken for a picture)
    const double t = steady_s();
    held += static_cast<float>(1 - std::exp((held_at - t) / 2)) * (std::max(lock, 0.f) - held), held_at = t;
    seen = seen || held >= 0.35f;
    if (air.recording.step(s.rec_on_arm && !o_sim, o.armed, recorder.on(), boot_s()))
      actions.record();
    show_recording(o, recorder.state());
    return o;
  };
  try {
    if (o.scan)
      actions.scan();
    actions.jobs(); // (as they were left)
    // (the decoders' threads ask the same for themselves)
    std::fprintf(stderr, "priority: %s (decoders and window)\n", raise_priority());
    const double t0 = steady_s();
    double next_status = t0 + 1, next_gain = t0 + 1;
    const bool presents = win.presentation_times();
    win.run(
        actions, pic.fd(), [&](Field &f) { return pic.take(f) || (card && card->take(f)); },
        [&] {
          if (!stop && s.mode() != (o.sim ? 2 : 0)) // (the menu's switch: the window goes on meanwhile)
            return listener.let_go();
          const double now = steady_s();
          if (now > next_gain) {
            next_gain = now + 1;
            reconnect();
            restart_card();
            if (replay.empty() && !o.sim) {
              if (std::string usb = usb_devices(); usb != usb_was || (cu_shut && now < usb_at + 10)) { // (just plugged in: not to be opened yet)
                if (usb != usb_was)
                  listener.soon(), usb_at = now;
                usb_was = std::move(usb);
                look_for_cu();
              }
              if (const bool cu = cu_there || cu_elrs(); cu != has_cu)
                has_cu = cu, actions.jobs();
              if (listener.left() && !rx2_elrs && !cu_elrs() && card_job != Job::Elrs)
                elrs.links.clear(); // (what came in as it was let go)
            }
            if (o.sim) {
              if (std::string usb = usb_devices(); usb != usb_was || (!usb_elrs && now < usb_at + 10)) {
                if (usb != usb_was)
                  listener.soon(), usb_at = now;
                usb_was = std::move(usb);
                look_for_any();
              }
              listen_for_sim();
            }
            if (cu_elrs())
              listener.run(nullptr, "", s.gain_db, true);
            if (adapters.empty() && card_job == Job::Off && seconds <= 0) { // (one plugged in now, or again; one that did not open: every 30 s)
              const std::vector<Plugged> now_there = plugged_analog(true);
              std::erase_if(places, [&](const Plugged &b) { return std::none_of(now_there.begin(), now_there.end(), [&](const Plugged &p) { return p.place() == b.place(); }); });
              if (std::any_of(now_there.begin(), now_there.end(), [&](const Plugged &p) { return p.can_open && std::none_of(places.begin(), places.end(), [&](const Plugged &b) { return b.place() == p.place(); }); }))
                why = "An adapter was plugged in: starting it";
              else if (!unopened.empty() && s.card == Job::Off && now > t0 + 30) // (not when the card failed: it would be started again)
                why = unopened;
            }
            for (Adapter *a : watching())
              if (s.gain_auto)
                a->steer_gain();
          }
          if (now > next_status) {
            next_status = now + 5;
            const auto line = [&](const std::string &name, Adapter &a) {
              const kp::DecoderStats st = a.stats();
              std::fprintf(stderr, "%5.1f s %s: %s; %s, sync S/N %.1f, %.0f %% of lines locked; %llu banks dropped, at most behind: %s\n", now - t0, name.c_str(), a.status().c_str(),
                           a.lost() ? "gone" : st.acquiring ? "searching" : "locked", st.sync_snr, 100 * st.lock_recent, static_cast<unsigned long long>(a.lost_banks()), a.behind().c_str());
            };
            for (size_t i = 0; i < adapters.size(); i++)
              line("adapter " + std::to_string(i), *adapters[i]);
            if (card_job == Job::Picture)
              line(card->name, *card_rx);
            if (rx2_elrs || cu_elrs() || card_job == Job::Elrs || listener.on())
              elrs.log(now - t0);
          }
          return stop.load() || !why.empty() || (seconds > 0 && now > t0 + seconds);
        },
        [&](const Shown &f) { timing.shown(f, presents, t0 + 2 + now_s() - steady_s()); }, // (the first 2 s, by the capture times' clock as it is now: the decoders find the picture)
        overlay, !o.sim ? &elrs.line : card ? card->stick_line() : nullptr);
  } catch (const std::exception &e) {
    why = e.what();
  }
  ending = true;
  if (back.valid())
    back.wait();
  card_ends = true;
  if (card_back.valid())
    card_back.wait();
  timing.report((strips_now() ? "strips " : "fields ") + std::to_string(pic.fields()), "line captured");
  for (size_t i = 0; i < adapters.size(); i++) {
    const kp::DecoderStats st = adapters[i]->stats();
    std::fprintf(stderr, "adapter %zu: %s, %s, %.0f %% of lines locked, banks dropped %llu\n", i,
                 adapters[i]->lost() ? "gone" : st.acquiring ? "searching" : "locked", st.colour ? "colour" : "no colour", 100 * st.lock_recent,
                 static_cast<unsigned long long>(adapters[i]->lost_banks()));
  }
  card_rx.reset();
  adapters.clear();
  sound.set(Sound::Of::Off);
  recorder.end();
  air.recording.cut();
  return why;
}

} // namespace fpv
