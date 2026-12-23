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

} // namespace

int run_digital(Settings &s, const std::string &video_in, bool fullscreen, int menu_tab, double seconds, const std::string &log, std::atomic<bool> &stop) {
  try {
    const std::string in = video_in.empty() ? "@fpvnow-video-" + std::to_string(getpid()) : video_in;
    H265Video video(in);
    int key_changes = 0;
    std::string key_said; // (what became of the key typed last)
    const auto config = [&] { return LinkProcess::Config{s.camera_id, s.camera_channel, s.retransmit, s.tx_qdb, key_changes}; };
    std::optional<LinkProcess> link; // (none: something else feeds the socket)
    if (video_in.empty())
      link.emplace(config(), in, stop);
    Timing timing(log);
    PerSecond rate;
    MenuActions actions; // (the menu's analog settings: nothing to tell here)
    actions.quit = [&] { stop = true; };
    actions.tune = actions.scan = actions.jobs = actions.picture = actions.gain = [] {};
    actions.link = [&] {
      if (link)
        link->set(config());
    };
    actions.key = [&](const std::string &typed) {
      key_said.clear();
      if (typed.empty())
        forget_link_key();
      else if (!save_link_key(typed)) {
        key_said = link_key(typed).empty() ? "Not a key: a passphrase has 8 to 63 characters" : "The key could not be saved";
        return;
      }
      key_changes++;
      actions.link();
    };
    char camera[48];
    std::snprintf(camera, sizeof camera, "Camera %04x \xc2\xb7 channel %d", s.camera_id, s.camera_channel);
    const auto overlay = [&] {
      Overlay o;
      const double now = now_s();
      if (link)
        link->tick();
      const LinkProcess::Live live = link ? link->live() : LinkProcess::Live{};
      const H265Video::Stats st = video.stats();
      rate.look(now, st);
      char b[96];
      std::vector<Figure> left{{link ? "Digital " + std::to_string(s.camera_channel) : "Digital"}}, right;
      const bool picture = now - st.t_picture < 0.5;
      if (picture) {
        std::snprintf(b, sizeof b, "%dx%d", st.width, st.height);
        left.push_back({b});
        const double ms = timing.recent_ms();
        if (ms >= 0) {
          std::snprintf(b, sizeof b, "Latency %4.1f ms", std::min(ms, 99.9));
          left.push_back({b, ms > 50 ? 1 : 0});
        }
        std::snprintf(b, sizeof b, "%3.0f fps", rate.fps);
        right.push_back({b});
        std::snprintf(b, sizeof b, "%4.1f Mbit/s", rate.mbps);
        right.push_back({b});
        std::snprintf(b, sizeof b, "Broken %3.0f%%", rate.damaged);
        right.push_back({b, rate.damaged > 10 ? 2 : rate.damaged > 1 ? 1 : 0});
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
      if (live.known)
        right.push_back(!s.retransmit ? Figure{"View only"} : live.up ? Figure{"Link both ways"} : Figure{"Camera not reached", 1});
      if (link && !link->problem().empty())
        o.status = link->problem();
      else if (link && s.retransmit && live.other_ground && now > link->up_since() + 10) // (its own run before can be meant for some seconds)
        o.status = "Another viewer is linked to this camera: turn Retransmission off to only watch";
      else if (!picture)
        o.status = !link        ? "Waiting for digital video on " + in
                   : !live.known ? "Starting the link"
                   : live.received.value_or(0) > 0 ? "Video is coming in, no picture yet"
                                                   : std::string("No video from the camera on channel ") + std::to_string(s.camera_channel);
      MenuState &m = o.menu;
      m.digital = true;
      m.tone = picture ? MenuState::Tone::Locked : MenuState::Tone::Searching;
      m.headline = picture ? "" : "No video";
      m.detail = o.status.empty() ? "Digital video" : o.status;
      m.camera = link ? camera : "Digital video";
      m.camera_note = link ? (!live.known ? "The link is not running" : live.received.value_or(0) <= 0 ? "Not heard" : live.up ? "Heard, and it hears this adapter" : "Heard") : "From " + in;
      m.has_key = has_link_key();
      m.key_note = !key_said.empty()       ? key_said
                   : live.key == "ours"  ? "It matches the camera's"
                   : live.key == "other" ? "The camera has another key"
                   : live.key == "none"  ? "The camera has no key"
                   : m.has_key           ? "Its passphrase, or the key itself. Not checked with the camera yet"
                                         : "Its passphrase, or the key itself; Enter saves it. Needed to change the camera's quality or channel, not for video";
      o.card = link ? "CH " + std::to_string(s.camera_channel) : "";
      if (s.info == Info::Full) {
        o.left = std::move(left), o.right = std::move(right);
      } else if (s.info == Info::Minimal) {
        o.left.push_back(left.front());
        for (const Figure &f : right)
          if (f.text.rfind("Signal", 0) == 0 || f.text.rfind("Lost", 0) == 0)
            o.right.push_back(f);
      }
      return o;
    };
    Window win(s, actions, fullscreen);
    if (menu_tab >= 0)
      win.show_menu(menu_tab);
    std::fprintf(stderr, "window: %s\ndigital video on %s; priority: %s\n", win.describe().c_str(), in.c_str(), raise_priority());
    const double t0 = now_s();
    double next_status = t0 + 5;
    const bool presents = win.presentation_times();
    win.run(
        video.fd(), [&](Field &f) { return video.take(f); },
        [&] {
          const double now = now_s();
          if (link && now > next_status) {
            next_status = now + 5;
            const LinkProcess::Live l = link->live();
            std::fprintf(stderr, "%5.1f s link: %s, %.0f packets/s, lost %.2f %%, repaired %.2f %%, %.0f dBm; %.0f fps, %.1f Mbit/s, broken %.0f %%\n", now - t0,
                         !l.known ? "not running" : l.up ? "both ways" : l.received.value_or(0) > 0 ? "one way" : "nothing heard", l.received.value_or(0), l.lost.value_or(NAN), l.repaired.value_or(NAN),
                         l.rssi.value_or(NAN), rate.fps, rate.mbps, rate.damaged);
          }
          return stop.load() || (seconds > 0 && now > t0 + seconds);
        },
        [&](const Shown &f) { timing.shown(f, presents, t0 + 2); }, overlay);
    stop = true; // (an adapter on its way to USB 3: not waited for)
    link.reset();
    const H265Video::Stats st = video.stats();
    timing.report("pictures " + std::to_string(st.pictures), "packet in");
    std::fprintf(stderr, "stream: %llu packets, %llu gaps, %llu frames, %llu with a loss; decoder: %llu pictures, opened again %llu times\n",
                 static_cast<unsigned long long>(st.in.packets), static_cast<unsigned long long>(st.in.gaps),
                 static_cast<unsigned long long>(st.in.aus), static_cast<unsigned long long>(st.in.damaged_aus),
                 static_cast<unsigned long long>(st.pictures), static_cast<unsigned long long>(st.reopened));
  } catch (const std::exception &e) {
    std::fprintf(stderr, "digital video: %s\n", e.what());
    return 1;
  }
  return 0;
}

} // namespace fpv
