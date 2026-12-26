// SPDX-License-Identifier: GPL-2.0-only
#include "digital.h"

#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <chrono>
#include <cstdio>
#include <exception>
#include <future>
#include <optional>

#include "card.h"
#include "decode.h"
#include "elrs_view.h"
#include "h265.h"
#include "link_process.h"
#include "mt_chip.h"
#include "recorder.h"
#include "sound.h"
#include "timing.h"
#include "usb_adapters.h"
#include "window.h"

namespace fpv {
namespace {

// Changes over the last second, from running totals
struct PerSecond {
  double at = 0;
  H265Video::Stats was;
  double fps = 0, mbps = 0, damaged = 0; // pictures and megabits a second; % of the frames with a loss in them
  void look(double now, const H265Video::Stats &st) {
    if (now - at < 1)
      return;
    if (at > 0) {
      const double s = now - at;
      const auto aus = static_cast<double>(st.in.aus - was.in.aus);
      fps = static_cast<double>(st.pictures - was.pictures) / s;
      mbps = 8e-6 * static_cast<double>(st.bytes - was.bytes) / s;
      damaged = aus > 0 ? 100 * static_cast<double>(st.in.damaged_aus - was.in.damaged_aus) / aus : 0;
    }
    at = now, was = st;
  }
};

std::string name(int id, int channel) {
  char b[48];
  std::snprintf(b, sizeof b, "Camera %04X \xc2\xb7 channel %d", id, channel);
  return b;
}

// A camera that is someone else's to fly: only watched, unless the menu then says otherwise
bool only_watch(const LinkProcess::Camera &c) { return c.other_ground || c.key == "other"; }

LinkRow row(const LinkProcess::Camera &c, bool shown) {
  std::string d = std::to_string(c.rssi) + " dBm";
  if (c.key == "ours")
    d += " \xc2\xb7 has your key";
  if (only_watch(c))
    d += std::string(" \xc2\xb7 ") + (c.other_ground ? "linked to another viewer" : "has another key") + ": opens without Retransmission";
  return {c.id, name(c.id, c.channel), d, shown};
}

const char *heard(const LinkProcess::Live &l) {
  if (!l.known)
    return "The link is not running";
  if (l.received.value_or(0) <= 0)
    return "Not heard";
  return l.up ? "Heard, and it hears this adapter" : "Heard";
}

const char *key_words(const std::string &camera_has, bool saved) {
  if (camera_has == "ours")
    return "It matches the camera's";
  if (camera_has == "other")
    return "The camera has another key";
  if (camera_has == "none")
    return "The camera has no key";
  return saved ? "Not checked with the camera yet" : "Needed to change its settings, not to watch. Passphrase or key, then Enter";
}

// Why the camera takes no commands: the first thing that is missing (beside_key: said where the key is typed in)
const char *locked(const LinkProcess::Live &l, bool picked, bool retransmit, bool saved, bool beside_key) {
  return !picked           ? "Pick a camera first (Find camera)"
         : !retransmit     ? "Turn on Retransmission first (Signal)"
         : !l.up           ? "Waiting for the camera to hear this adapter"
         : l.key == "none" ? "The camera has no key, so its settings cannot be changed from here"
         : saved && l.key != "other" ? "Not just now"
         : beside_key      ? "Needs the camera's own key"
                           : "Needs the camera's own key (Camera settings)";
}

// An adapter on ExpressLRS beside the link: the computer's own card, or the 8812BU the link leaves free. Opened on a thread of
// its own (it takes seconds: a switch to USB 3 too), and again when that failed or it went away
class Listener {
public:
  Listener(Sound &sound, Recorder &rec, ElrsLinks &links) : _none(1, false, rec, sound), _links(links) {}
  ~Listener() { close(); }
  // Often, while one is to listen: the card (on), or null: the 8812BU that is not at `not_on` (the link's: LinkProcess::port)
  void run(Card *card, const std::string &not_on, double gain_db) {
    const double now = steady_s();
    if (_opening.valid()) {
      if (_opening.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
        return;
      _next = now + 2;
      try {
        _rx = _opening.get();
        _error.clear();
        std::fprintf(stderr, "ExpressLRS: %s listens\n", _rx->describe().c_str());
      } catch (const std::exception &e) {
        if (_error != e.what())
          std::fprintf(stderr, "ExpressLRS: %s\n", e.what());
        _error = e.what();
      }
    }
    if ((_rx && !_rx->lost()) || now < _next) // (one that fails at once: not again at once)
      return;
    if (_rx)
      _error = "It is gone: check its cable";
    _stop = false;
    _opening = std::async(std::launch::async, [this, card, not_on, gain_db, gone = std::move(_rx)]() mutable {
      gone.reset();
      const auto listens = [&](std::unique_ptr<Adapter> a) {
        a->listen_elrs(&_links);
        return a;
      };
      if (card)
        return listens(card->open(0, gain_db, {}, _none));
      std::string why = "ELRS needs an RTL8812BU as the second adapter";
      for (const Plugged &p : usb3_8812bus({not_on}, _stop))
        try {
          if (!_stop)
            return listens(std::make_unique<Adapter>(0, wsdr::kPid8812bu, &p, 0, true, gain_db, kp::PictureOpts{}, _none));
        } catch (const std::exception &e) {
          why = e.what();
        }
      throw std::runtime_error(why);
    });
  }
  void close() {
    _stop = true; // (its wait for USB 3)
    if (_opening.valid())
      _opening.wait(), _opening = {};
    _rx.reset();
    _error.clear(), _next = 0;
  }
  bool on() const { return _rx != nullptr; }
  std::string words(const ElrsView &v) const { return _rx ? v.adapter_words(_rx->lost_banks()) : _error.empty() ? "Starting" : _error; }

private:
  Picture _none; // (an adapter's fields go to one: it gives none here)
  ElrsLinks &_links;
  std::atomic<bool> _stop{false};
  std::unique_ptr<Adapter> _rx;
  std::string _error;
  double _next = 0;
  std::future<std::unique_ptr<Adapter>> _opening; // (last: waited for before what it uses goes)
};

} // namespace

std::string run_digital(Window &win, Settings &s, Sound &sound, Recorder &recorder, Card *card, UartSticks &uart, StickNav &air, const std::string &video_in, int adapters, double seconds, const std::string &log, std::atomic<bool> &stop) {
  std::string why;
  try {
    const std::string in = video_in.empty() ? "@fpvnow-video-" + std::to_string(getpid()) : video_in;
    const auto sound_on = [&] { sound.set(s.sound ? Sound::Of::Digital : Sound::Of::Off); };
    sound_on();
    H265Video video(
        in,
        [&](const uint8_t *opus, size_t n, uint16_t seq, uint32_t time) {
          sound.packet(opus, n, seq, time);
          recorder.sound(opus, n, now_s());
        },
        [&](const now::AccessUnit &au, double t) { recorder.frame(au, t); });
    int moving = 0;       // the channel the camera was last moved to (0: not moved)
    std::string key_said; // (what became of the key typed last)
    // ExpressLRS beside it, by the second 8812BU, which then does not help the link, or by the computer's own card
    const bool radio = video_in.empty();
    if (!radio)
      card = nullptr;
    std::optional<LinkProcess> link; // (none: something else feeds the socket)
    // (the job beside the link: a second USB adapter's where there is one, else the card's; a card already on ExpressLRS
    // stays there: a radio's sticks may be steering by it)
    const bool can_carry = card && !card->link_adapter().empty();
    const auto card_tx = [&] { return can_carry && s.tx_port == kCardPlace; }; // (chosen for the link)
    const auto two = [&] { return link && adapters > 1 && link->adapters().size() + link->for_card() > 1; };
    const auto rx2_elrs = [&] { return radio && adapters > 1 && s.rx2 == Job::Elrs && (two() || !card); };
    const auto card_elrs = [&] { return card && s.card == Job::Elrs && !card_tx() && link->looked(); };
    const auto card_video = [&] { return can_carry && (s.card == Job::Picture || card_tx()) ? card : nullptr; }; // (it may carry the link)
    ElrsView elrs(uart, air);
    Listener listener(sound, recorder, elrs.links);
    // (no camera picked yet: now_link's own first id and channel, only to scan from: nothing is sent)
    const auto config = [&] {
      const int n = s.rx2 == Job::Picture ? adapters : 1;
      return s.camera_id > 0 ? LinkProcess::Config{s.camera_id, s.camera_channel, s.retransmit, s.tx_qdb, n, s.tx_port, card_video()}
                             : LinkProcess::Config{0x5742, 36, false, s.tx_qdb, n, s.tx_port, card_video()};
    };
    if (radio)
      link.emplace(config(), in);
    int card_asked = -1; // (what for: ExpressLRS; -1: not yet, and it may still be on from analog)
    const auto card_job = [&] { // (while the link has it, the link gives it back; on ExpressLRS: once it is known whether there are two on USB)
      if (card && !link->on_card() && (s.card != Job::Elrs || link->looked()))
        card_asked = card_elrs(), card->want(card_asked > 0);
    };
    Timing timing(log);
    PerSecond rate;
    MenuActions actions;
    actions.quit = [&] { stop = true; };
    actions.record = [&] { recorder.toggle(false); };
    actions.sound = sound_on;
    actions.link = [&] {
      if (link)
        link->set(config());
    };
    actions.jobs = [&] { // (what one job had is free before the other's takes it)
      listener.close();
      elrs.links.clear();
      actions.link();
      card_job();
    };
    actions.transmitter = [&] {
      actions.jobs(); // (RX2 is the other one now)
      if (link)
        link->restart(); // (also where the one picked was chosen before, but was not there)
    };
    actions.scan = [&] {
      if (link)
        link->scan();
    };
    actions.camera = [&](int id) {
      for (const LinkProcess::Camera &c : link->scanned().found)
        if (c.id == id) {
          s.camera_id = id, s.camera_channel = c.channel, moving = 0;
          if (only_watch(c))
            s.retransmit = false;
          s.save();
          actions.link();
          break;
        }
    };
    actions.quality = [&](const std::string &q) { link->quality(q); };
    actions.move = [&](int channel) { link->move(channel); };
    actions.setting = [&](const std::string &name, const std::string &value) { link->setting(name, value); };
    actions.key = [&](const std::string &typed) {
      key_said.clear();
      if (typed.empty())
        forget_link_key();
      else
        key_said = save_link_key(typed);
      if (link && key_said.empty())
        link->restart();
    };
    const auto overlay = [&] {
      Overlay o;
      const H265Video::Stats st = video.stats();
      const bool picture = std::abs(now_s() - st.t_picture) < 0.5; // (one of later than now: the clock was set back)
      const bool had_card = link && link->on_card();
      if (link)
        link->tick(picture, rate.fps > 15 && rate.damaged < 20);
      const bool on_card = link && link->on_card();
      if (card && !on_card && (had_card || card->settle() || card_elrs() != card_asked))
        card_job(); // (the link has let go of it; chosen anew meanwhile; or a second one on USB came or went)
      if (card_elrs() && card->on() && !on_card)
        listener.run(card, "", s.gain_db);
      else if (rx2_elrs() && link->alone())
        listener.run(nullptr, link->port(), s.gain_db);
      else
        listener.close(); // (the link starts again, perhaps on the only adapter left: it goes first)
      const LinkProcess::Live live = link ? link->live() : LinkProcess::Live{};
      if (link && s.camera_id > 0 && link->channel() != s.camera_channel) // (moved)
        s.camera_channel = link->channel(), s.save();
      const LinkProcess::Scan scan = link ? link->scanned() : LinkProcess::Scan{};
      rate.look(steady_s(), st);
      char b[96];
      std::vector<Figure> left{{"Digital" + (s.camera_id > 0 ? " " + std::to_string(s.camera_channel) : "")}}, right;
      const bool picked = s.camera_id > 0;
      // how it is linked: first, so on top, where its coming and going moves no figure
      Figure linked; // (the HUD's)
      if (picked && live.known && !s.retransmit)
        right.push_back({"View only"}), linked = {"VIEW ONLY"};
      else if (picked && live.one_way)
        right.push_back({"One-way", 1}), linked = {"ONE-WAY", 1};
      else if (picked && live.known && !live.up)
        right.push_back({"Camera not reached", 1}), linked = {"NOT REACHED", 1};
      const auto level = [](double v, double fair, double poor) { return v > poor ? 2 : v > fair ? 1 : 0; };
      if (picture) {
        const double ms = timing.recent_ms();
        if (ms >= 0) {
          std::snprintf(b, sizeof b, "Latency %4.1f ms", std::min(ms, 99.9));
          left.push_back({b, ms > 50 ? 1 : 0});
        }
        std::snprintf(b, sizeof b, "%3.0f fps", rate.fps);
        right.push_back({b});
        std::snprintf(b, sizeof b, "%4.1f Mbit/s", rate.mbps);
        right.push_back({b});
      } else {
        timing.forget_recent();
      }
      // the link's own figures (one it does not say: left out)
      const auto figure = [&](const char *form, const std::optional<double> &v, double fair, double poor) {
        if (!v)
          return;
        std::snprintf(b, sizeof b, form, *v);
        right.push_back({b, level(*v, fair, poor)});
      };
      figure("Repaired %3.0f%%", live.repaired, 10, 30);
      figure("Lost %3.0f%%", live.lost, 1, 5);
      if (live.rssi) {
        std::snprintf(b, sizeof b, "Signal %4.0f dBm", *live.rssi);
        right.push_back({b, level(-*live.rssi, 78, 85)});
      }
      { // the same for the HUD: how it is linked in its top line, the signal large. Its rows end at the screen's edge: numbers at the width of their longest, and what comes and goes first
        HudPanel &h = o.video;
        if (s.info != Info::None) {
          const bool full = s.info == Info::Full;
          if (full || linked.text == "ONE-WAY")
            h.head = linked;
          std::vector<Figure> row{left[0]}, rest;
          if (live.rssi) {
            h.big = {std::to_string(std::lround(*live.rssi)), level(-*live.rssi, 78, 85)}, h.unit = "dBm";
            h.bars[0] = {static_cast<float>(std::clamp((*live.rssi + 90) / 50, 0.0, 1.0)), h.big.level};
          }
          if (live.lost)
            h.beside = {"Lost " + std::to_string(std::lround(*live.lost)) + "%", level(*live.lost, 1, 5)};
          if (const double ms = timing.recent_ms(); full && picture && ms >= 0) {
            std::snprintf(b, sizeof b, "%.1f", std::min(ms, 99.9));
            row.push_back({hud_number(b, 4) + " ms", ms > 50 ? 1 : 0});
          }
          if (full && live.repaired && *live.repaired >= 0.5) // (none: left out, for room)
            rest.push_back({"Repaired " + hud_number(static_cast<int>(std::lround(*live.repaired)), 2) + "%", level(*live.repaired, 10, 30)});
          if (full && picture) {
            rest.push_back({hud_number(static_cast<int>(std::lround(rate.fps)), 2) + " fps"});
            std::snprintf(b, sizeof b, "%.1f", rate.mbps);
            rest.push_back({hud_number(b, 4) + " Mbit/s"});
          }
          h.rows.push_back(row);
          if (full)
            h.rows.push_back(rest);
        }
      }
      if (link && !link->problem().empty())
        o.status = link->problem() + (link->adapters().empty() && can_carry && !card_video() ? ", or set the built-in Wi-Fi to Video (Signal)" : "");
      else if (s.retransmit && live.other_ground)
        o.status = "Another viewer is linked to this camera: turn Retransmission off to only watch";
      else if (scan.running)
        o.status = "Scanning: looking for cameras on every channel";
      else if (link && !live.known)
        o.status = "Starting the link";
      else if (link && !picked)
        o.status = "Pick a camera: click the picture, then Scan";
      else if (!picture)
        o.status = live.received.value_or(0) > 0 ? "Video is coming in, no picture yet" : "No video from the camera on channel " + std::to_string(s.camera_channel);
      MenuState &m = o.menu;
      m.tone = picture ? MenuState::Tone::Locked : MenuState::Tone::Searching;
      m.headline = picture ? "" : "No video";
      m.detail = o.status.empty() ? "Watching " + name(s.camera_id, s.camera_channel) : link && live.known && !picked && !scan.running && link->problem().empty() ? "Pick a camera: Scan, then click yours" : o.status;
      m.scanning = scan.running, m.scanned = scan.done, m.scan_step = scan.step, m.scan_steps = scan.steps;
      std::vector<LinkProcess::Camera> found = scan.found; // yours first, then the strongest: not all may fit
      std::stable_sort(found.begin(), found.end(), [](const LinkProcess::Camera &a, const LinkProcess::Camera &b) {
        return std::pair(a.key == "ours", a.rssi) > std::pair(b.key == "ours", b.rssi);
      });
      for (const LinkProcess::Camera &c : found)
        m.cameras.push_back(row(c, c.id == s.camera_id && c.channel == s.camera_channel));
      if (picked)
        m.camera = name(s.camera_id, s.camera_channel), m.camera_note = heard(live);
      if (radio && (s.retransmit || can_carry) && link->adapters().size() + can_carry > 1) {
        m.tx_port = link->port();
        if (m.tx_port.empty()) { // (on its way: the one it will be)
          const Plugged *a = link_adapter(link->adapters(), s.tx_port);
          m.tx_port = card_tx() ? kCardPlace : a ? a->place() : "";
        }
        const std::string built_in = "Built-in" + (can_carry ? " \xc2\xb7 " + card->name : " Wi-Fi");
        std::string chosen = s.tx_port == kCardPlace ? built_in : "USB " + s.tx_port;
        for (const Plugged &p : link->adapters()) { // (by its model; two of a kind: and the USB port)
          const auto same = std::count_if(link->adapters().begin(), link->adapters().end(), [&](const Plugged &q) { return q.model == p.model; });
          const std::string words = p.model + (same > 1 ? " \xc2\xb7 USB " + p.place() : "");
          if (p.place() == s.tx_port)
            chosen = words;
          if (p.place() == m.tx_port || m.tx_port.empty() || !rx2_elrs()) // (one on ExpressLRS goes from channel to channel: not to be chosen)
            m.tx_ports.push_back(p.place()), m.tx_names.push_back(words);
        }
        if (can_carry && !card_elrs())
          m.tx_ports.push_back(kCardPlace), m.tx_names.push_back(built_in);
        // (the only one on USB, in another port than when it was chosen: still that one)
        m.tx_note = !s.tx_port.empty() && s.tx_port != m.tx_port && (card_tx() || link->adapters().size() > 1) ? chosen + " could not be used"
                    : std::string(s.retransmit ? "Also receives" : "Only receives") + (card_tx() ? ". No Wi-Fi or sleep while used" : "");
        if (m.tx_ports.size() == 1)
          m.tx_note += ". The other one is on ELRS";
      }
      if (two() || rx2_elrs())
        m.adapters.push_back({AdapterRow::Kind::Second, "Second adapter", rx2_elrs() ? listener.words(elrs) : s.rx2 == Job::Off ? "Not used" : !live.known ? "Starting" : live.second ? "Helps to receive the video" : "Not helping now"});
      if (card) {
        const std::string why = card->words();
        m.adapters.push_back({AdapterRow::Kind::Card, card->title(), card_video() && !card_tx() && !link->adapters().empty() ? "Takes over when no USB adapter is plugged in"
                              : !why.empty()         ? why
                              : on_card              ? "Carries the link"
                              : card_elrs()          ? listener.words(elrs)
                                                     : card->idle_words(),
                              can_carry});
      }
      m.elrs_tab = !m.adapters.empty();
      // (one that was lost: its links' figures say so; one that never listened: none)
      const bool job = rx2_elrs() || card_elrs();
      elrs.show(o, s, !job || (!listener.on() && elrs.links.channels() == 0) ? "" : card_elrs() ? ElrsView::card(*card) : ElrsView::rx2());
      if (job && !listener.on())
        m.elrs_note = ElrsView::deaf(s);
      m.has_key = has_link_key();
      m.commands = live.commands && live.moving_to == 0, m.quality = live.quality, m.camera_channel = s.camera_channel;
      if (live.moving_to > 0)
        moving = live.moving_to;
      m.move_note = link && link->busy()                    ? link->said()
                    : live.moving_to > 0                      ? "Moving to channel " + std::to_string(moving) + ": it goes back by itself if the link does not hold there"
                    : !live.commands                        ? locked(live, picked, s.retransmit, m.has_key, false)
                    : moving > 0 && moving != s.camera_channel ? "The link did not hold on channel " + std::to_string(moving) + ": back on " + std::to_string(s.camera_channel)
                                                            : "Moves the camera and this adapter together. If the link does not hold there, both come back after 10 s. Do it on the ground";
      m.locked_note = live.moving_to > 0 || (link && link->busy()) ? m.move_note : locked(live, picked, s.retransmit, m.has_key, true);
      m.settings = live.settings;
      if (link)
        m.setting_note = link->said();
      m.sound = st.in.audio > 0;
      m.key_note = !key_said.empty() ? key_said : key_words(live.key, m.has_key);
      o.card = picked ? "CH " + std::to_string(s.camera_channel) : "";
      if (s.info == Info::Full) {
        o.left = std::move(left), o.right = std::move(right);
      } else if (s.info == Info::Minimal) {
        o.left.push_back(left.front());
        for (const Figure &f : right)
          if (f.text == "One-way" || f.text.rfind("Signal", 0) == 0 || f.text.rfind("Lost", 0) == 0)
            o.right.push_back(f);
      }
      show_recording(o, recorder.state());
      return o;
    };
    actions.jobs(); // (as they were left)
    std::fprintf(stderr, "digital video on %s; priority: %s\n", in.c_str(), raise_priority());
    const double t0 = steady_s();
    double next_status = t0 + 5;
    const bool presents = win.presentation_times();
    win.run(
        actions, video.fd(), [&](Field &f) { return video.take(f); },
        [&] {
          const double now = steady_s();
          if (link && now > next_status) {
            next_status = now + 5;
            const LinkProcess::Live l = link->live();
            std::fprintf(stderr, "%5.1f s link: %s, %.0f packets/s, lost %.2f %%, repaired %.2f %%, %.0f dBm; %.0f fps, %.1f Mbit/s, broken %.0f %%\n", now - t0,
                         !l.known ? "not running" : l.up ? "both ways" : l.received.value_or(0) > 0 ? "one way" : "nothing heard", l.received.value_or(0), l.lost.value_or(NAN), l.repaired.value_or(NAN),
                         l.rssi.value_or(NAN), rate.fps, rate.mbps, rate.damaged);
            if (listener.on())
              elrs.log(now - t0);
          }
          return stop.load() || !s.digital || (seconds > 0 && now > t0 + seconds);
        },
        [&](const Shown &f) { timing.shown(f, presents, t0 + 2 + now_s() - steady_s()); }, overlay);
    link.reset();
    const H265Video::Stats st = video.stats();
    timing.report("pictures " + std::to_string(st.pictures), "packet in");
    std::fprintf(stderr, "stream: %llu packets, %llu gaps, %llu frames, %llu with a loss; decoder: %llu pictures, opened again %llu times\n",
                 static_cast<unsigned long long>(st.in.packets), static_cast<unsigned long long>(st.in.gaps),
                 static_cast<unsigned long long>(st.in.aus), static_cast<unsigned long long>(st.in.damaged_aus),
                 static_cast<unsigned long long>(st.pictures), static_cast<unsigned long long>(st.reopened));
    std::fprintf(stderr, "sound: %llu packets, %llu lost\n", static_cast<unsigned long long>(st.in.audio), static_cast<unsigned long long>(st.in.audio_lost));
  } catch (const std::exception &e) {
    why = e.what();
  }
  sound.set(Sound::Of::Off);
  recorder.end();
  return why;
}

} // namespace fpv
