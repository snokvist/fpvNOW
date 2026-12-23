// SPDX-License-Identifier: GPL-2.0-only
#include "digital.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <exception>

#include "decode.h"
#include "h265.h"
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

int run_digital(Settings &s, const std::string &video_in, bool fullscreen, double seconds, const std::string &log, std::atomic<bool> &stop) {
  try {
    H265Video video(video_in);
    Timing timing(log);
    PerSecond rate;
    MenuActions actions; // (the menu's analog settings: nothing to tell here)
    actions.quit = [&] { stop = true; };
    actions.tune = actions.scan = actions.jobs = actions.picture = actions.gain = [] {};
    const auto overlay = [&] {
      Overlay o;
      const double now = now_s();
      const H265Video::Stats st = video.stats();
      rate.look(now, st);
      char b[96];
      std::vector<Figure> left{{"Digital"}}, right;
      if (now - st.t_picture < 0.5) {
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
        o.menu.tone = MenuState::Tone::Locked;
        o.menu.detail = "Digital video";
      } else {
        timing.forget_recent();
        o.status = "Waiting for digital video on " + video_in;
        o.menu.tone = MenuState::Tone::Searching;
        o.menu.headline = "No video", o.menu.detail = o.status;
      }
      if (s.info != Info::None)
        o.left = std::move(left), o.right = std::move(right);
      return o;
    };
    Window win(s, actions, fullscreen);
    std::fprintf(stderr, "window: %s\ndigital video on %s; priority: %s\n", win.describe().c_str(), video_in.c_str(), raise_priority());
    const double t0 = now_s();
    const bool presents = win.presentation_times();
    win.run(
        video.fd(), [&](Field &f) { return video.take(f); }, [&] { return stop.load() || (seconds > 0 && now_s() > t0 + seconds); },
        [&](const Shown &f) { timing.shown(f, presents, t0 + 2); }, overlay);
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
