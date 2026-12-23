// SPDX-License-Identifier: GPL-2.0-only
#include "digital.h"

#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <exception>
#include <optional>

#include "decode.h"
#include "h265.h"
#include "link_process.h"
#include "recorder.h"
#include "sound.h"
#include "timing.h"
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
  return saved ? "Not checked with the camera yet" : "Marks your camera in the scan; not needed to watch. Its passphrase or key, then Enter";
}

} // namespace

std::string run_digital(Window &win, Settings &s, Sound &sound, Recorder &recorder, const std::string &video_in, int adapters, double seconds, const std::string &log, std::atomic<bool> &stop) {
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
    // (no camera picked yet: now_link's own first id and channel, only to scan from: nothing is sent)
    const auto config = [&] {
      return s.camera_id > 0 ? LinkProcess::Config{s.camera_id, s.camera_channel, s.retransmit, s.tx_qdb, adapters}
                             : LinkProcess::Config{0x5742, 36, false, s.tx_qdb, adapters};
    };
    std::optional<LinkProcess> link; // (none: something else feeds the socket)
    if (video_in.empty())
      link.emplace(config(), in);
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
      const double now = now_s();
      const H265Video::Stats st = video.stats();
      const bool picture = now - st.t_picture < 0.5;
      if (link)
        link->tick(picture, rate.fps > 15 && rate.damaged < 20);
      const LinkProcess::Live live = link ? link->live() : LinkProcess::Live{};
      if (link && s.camera_id > 0 && link->channel() != s.camera_channel) // (moved)
        s.camera_channel = link->channel(), s.save();
      const LinkProcess::Scan scan = link ? link->scanned() : LinkProcess::Scan{};
      rate.look(now, st);
      char b[96];
      std::vector<Figure> left{{"Digital" + (s.camera_id > 0 ? " " + std::to_string(s.camera_channel) : "")}}, right;
      const bool picked = s.camera_id > 0;
      // how it is linked: first, so on top, where its coming and going moves no figure
      if (picked && live.known && !s.retransmit)
        right.push_back({"View only"});
      else if (picked && live.one_way)
        right.push_back({"One-way", 1});
      else if (picked && live.known && !live.up)
        right.push_back({"Camera not reached", 1});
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
        right.push_back({b, *v > poor ? 2 : *v > fair ? 1 : 0});
      };
      figure("Repaired %3.0f%%", live.repaired, 10, 30);
      figure("Lost %3.0f%%", live.lost, 1, 5);
      if (live.rssi) {
        std::snprintf(b, sizeof b, "Signal %4.0f dBm", *live.rssi);
        right.push_back({b, *live.rssi < -85 ? 2 : *live.rssi < -78 ? 1 : 0});
      }
      if (link && !link->problem().empty())
        o.status = link->problem();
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
      m.detail = o.status.empty() ? "Watching " + name(s.camera_id, s.camera_channel) : o.status;
      m.scanning = scan.running, m.scanned = scan.done, m.scan_step = scan.step, m.scan_steps = scan.steps;
      for (const LinkProcess::Camera &c : scan.found)
        m.cameras.push_back(row(c, c.id == s.camera_id && c.channel == s.camera_channel));
      m.camera = picked ? name(s.camera_id, s.camera_channel) : "No camera picked";
      m.camera_note = picked ? heard(live) : "Scan, then click yours";
      m.adapters_note = std::string(!live.known ? "The link is not running" : picked && s.retransmit ? "One receives and transmits" : "One receives") + (live.second ? ", the second helps it receive" : "");
      m.commands = live.commands && live.moving_to == 0, m.quality = live.quality, m.camera_channel = s.camera_channel;
      if (live.moving_to > 0)
        moving = live.moving_to;
      m.move_note = link && link->busy()                    ? link->said()
                    : live.moving_to > 0                      ? "Moving to channel " + std::to_string(moving) + ": it goes back by itself if the link does not hold there"
                    : !live.commands                        ? "Can be changed when the camera is linked both ways (Signal: Retransmission) and has your key (Signal: The camera's key)"
                    : moving > 0 && moving != s.camera_channel ? "The link did not hold on channel " + std::to_string(moving) + ": back on " + std::to_string(s.camera_channel)
                                                            : "Moves the camera and this adapter together. If the link does not hold there, both come back after 10 s. Do it on the ground";
      m.settings = live.settings;
      if (link)
        m.setting_note = link->said();
      m.sound = st.in.audio > 0;
      m.has_key = has_link_key();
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
    std::fprintf(stderr, "digital video on %s; priority: %s\n", in.c_str(), raise_priority());
    const double t0 = now_s();
    double next_status = t0 + 5;
    const bool presents = win.presentation_times();
    win.run(
        actions, video.fd(), [&](Field &f) { return video.take(f); },
        [&] {
          const double now = now_s();
          if (link && now > next_status) {
            next_status = now + 5;
            const LinkProcess::Live l = link->live();
            std::fprintf(stderr, "%5.1f s link: %s, %.0f packets/s, lost %.2f %%, repaired %.2f %%, %.0f dBm; %.0f fps, %.1f Mbit/s, broken %.0f %%\n", now - t0,
                         !l.known ? "not running" : l.up ? "both ways" : l.received.value_or(0) > 0 ? "one way" : "nothing heard", l.received.value_or(0), l.lost.value_or(NAN), l.repaired.value_or(NAN),
                         l.rssi.value_or(NAN), rate.fps, rate.mbps, rate.damaged);
          }
          return stop.load() || !s.digital || (seconds > 0 && now > t0 + seconds);
        },
        [&](const Shown &f) { timing.shown(f, presents, t0 + 2); }, overlay);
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
