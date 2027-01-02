// SPDX-License-Identifier: GPL-2.0-only
// The recorder (src/recorder.cpp) with digital video: a recording that goes on in a new file, as the stream's parameters
// changed, keeps its sound track also when the camera's sound comes back later than its picture. One that never had sound,
// and the next recording after one that had, have none. A full file: it goes on in the next, no picture missing. A camera whose clock for
// its sound is off: its times follow. (Skipped where GStreamer has no Matroska writer.)
#include <gst/app/gstappsink.h>
#include <gst/gst.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "../src/h265.h"
#include "../src/recorder.h"

namespace fs = std::filesystem;

namespace fpv {
double now_s() { return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count(); }
double steady_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
const char *raise_priority() { return ""; }
} // namespace fpv

namespace {

int g_fail = 0;
void check(bool ok, const std::string &what) {
  std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
  g_fail += !ok;
}

std::vector<uint8_t> bytes(const char *hex) {
  std::vector<uint8_t> v;
  for (; hex[0] && hex[1]; hex += 2)
    v.push_back(static_cast<uint8_t>(std::stoi(std::string(hex, 2), nullptr, 16)));
  return v;
}
// A black picture, 64 x 64 or 128 x 64 (x265's), each one to start from
const char *const kVps = "40010c01ffff0408000003009fa800000300003fba0240";
const char *const kSps[2] = {"4201010408000003009fa800000300003fa020810596e92930bffc00040005a830303020000003002000000641",
                             "4201010408000003009fa800000300003fa010204165ba4a4c2fff000100016a0c0c0c080000030008000003019040"};
const char *const kPps[2] = {"4401c0718112", "4401c0718312"};
const char *const kSlice[2] = {"2801ac1ae0f06b10cffe261358573b479f80", "2801ac1ad132f06b10cffe261358573b479e80e24d1e1a1d71c0"};
now::AccessUnit picture(int size) {
  now::AccessUnit u;
  for (const char *n : {kVps, kSps[size], kPps[size], kSlice[size]}) {
    const std::vector<uint8_t> b = bytes(n);
    u.data.insert(u.data.end(), {0, 0, 0, 1}), u.data.insert(u.data.end(), b.begin(), b.end());
  }
  u.irap = true, u.sps = bytes(kSps[size]);
  return u;
}

fs::path g_dir;
std::vector<fs::path> files() { // in the order they were begun: "DATE TIME.mkv", "DATE TIME 2.mkv", ...
  std::vector<fs::path> v;
  std::error_code ec;
  for (const auto &e : fs::directory_iterator(g_dir / "Videos/fpvNOW", ec))
    v.push_back(e.path());
  const auto key = [](const fs::path &p) { return std::pair(p.stem().string().substr(0, 19), p.stem().string()); };
  std::sort(v.begin(), v.end(), [&](const fs::path &a, const fs::path &b) { return key(a) < key(b); });
  return v;
}
bool wait_for(const auto &what) {
  for (int i = 0; i < 1000 && !what(); i++)
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  return what();
}
bool has_sound(const fs::path &p) { // (its track's kind, in the file as text)
  std::ifstream f(p, std::ios::binary);
  const std::string s{std::istreambuf_iterator<char>(f), {}};
  return s.find("A_OPUS") != std::string::npos;
}

// When its packets of sound are to be heard (s)
std::vector<double> sound_times(const fs::path &p) {
  std::vector<double> v;
  GstElement *pipe = gst_parse_launch("filesrc name=f ! matroskademux name=d  d.audio_0 ! queue max-size-time=0 ! appsink name=s sync=false  d.video_0 ! queue max-size-time=0 ! fakesink sync=false async=false", nullptr);
  GstElement *f = gst_bin_get_by_name(GST_BIN(pipe), "f"), *sink = gst_bin_get_by_name(GST_BIN(pipe), "s");
  g_object_set(f, "location", p.c_str(), nullptr);
  gst_element_set_state(pipe, GST_STATE_PLAYING);
  while (GstSample *x = gst_app_sink_try_pull_sample(GST_APP_SINK(sink), 5 * GST_SECOND))
    v.push_back(static_cast<double>(GST_BUFFER_PTS(gst_sample_get_buffer(x))) / GST_SECOND), gst_sample_unref(x);
  gst_element_set_state(pipe, GST_STATE_NULL);
  gst_object_unref(f), gst_object_unref(sink), gst_object_unref(pipe);
  return v;
}
size_t pictures_in(const fs::path &p) { // (their slices, by their bytes)
  std::ifstream f(p, std::ios::binary);
  const std::string s{std::istreambuf_iterator<char>(f), {}};
  const std::vector<uint8_t> b = bytes(kSlice[0]);
  size_t n = 0;
  for (size_t at = 0; (at = s.find(std::string(b.begin(), b.end()), at)) != std::string::npos; at++)
    n++;
  return n;
}

double g_t = 1e9; // (the time the packets carry: made up)
void video(fpv::Recorder &r, int size, int n, bool sound) {
  for (int i = 0; i < n; i++, g_t += 0.02) {
    const uint8_t opus[3] = {0xf8, 0xff, 0xfe};
    if (sound)
      r.sound(opus, sizeof opus, g_t);
    r.frame(picture(size), g_t);
  }
}

} // namespace

int main(int argc, char **argv) {
  char tmp[] = "/tmp/recorder_test.XXXXXX";
  if (!mkdtemp(tmp))
    return 1;
  g_dir = tmp;
  setenv("HOME", tmp, 1), setenv("XDG_CONFIG_HOME", tmp, 1);
  gst_init(&argc, &argv);
  for (const char *e : {"matroskamux", "h265parse", "filesink"})
    if (GstElementFactory *f = gst_element_factory_find(e); !f) {
      std::printf("no %s here: skipped\n", e), fs::remove_all(g_dir);
      return 77;
    } else {
      gst_object_unref(f);
    }
  {
    fpv::Recorder r;
    // Sound; another size after a pause of 1.2 s, its sound 0.6 s after its picture
    video(r, 0, 5, true);
    r.toggle(false);
    video(r, 0, 50, true);
    g_t += 1.2;
    video(r, 1, 30, false);
    check(wait_for([] { return files().size() == 2; }), "another size: another file"); // (it is begun before the sound is back)
    video(r, 1, 50, true);
    r.end();
    // The next recording, no sound for longer than a second before it
    g_t += 5;
    r.toggle(false);
    video(r, 0, 50, false);
    r.end();
    // ... and another size in one without
    g_t += 5;
    r.toggle(false);
    video(r, 0, 20, false), video(r, 1, 20, false);
    r.end();
  } // (all is written then)
  const std::vector<fs::path> f = files();
  check(f.size() == 5, "five files");
  if (f.size() == 5) {
    check(has_sound(f[0]) && has_sound(f[1]), "both have sound");
    check(!has_sound(f[2]), "the next recording: a camera without sound");
    check(!has_sound(f[3]) && !has_sound(f[4]), "two files of it");
  }
  fs::remove_all(g_dir / "Videos");
  {
    fpv::Recorder r(1 << 20);
    now::AccessUnit u = picture(0);
    u.data.insert(u.data.end(), {0, 0, 0, 1, 38 << 1, 1}), u.data.insert(u.data.end(), 20000, 0xff), u.data.push_back(0x80); // (filler)
    const uint8_t opus[3] = {0xf8, 0xff, 0xfe};
    g_t += 5;
    r.sound(opus, sizeof opus, g_t), r.toggle(false);
    for (int i = 0; i < 200; i++, g_t += 0.02) {
      r.sound(opus, sizeof opus, g_t), r.frame(u, g_t);
      std::this_thread::sleep_for(std::chrono::milliseconds(3)); // (as its size is looked at)
    }
  }
  size_t n = 0, silent = 0;
  const std::vector<fs::path> full = files();
  for (const fs::path &p : full)
    n += pictures_in(p), silent += !has_sound(p);
  check(full.size() >= 3 && full.size() <= 5, "full files: " + std::to_string(full.size()) + " of them, 4 MB by 1");
  check(n == 200 && silent == 0, "all pictures are in them: " + std::to_string(n) + ", and sound in each");
  for (const double off : {-0.0095, 0.0095, 0.}) { // the sound's clock; it comes up to 15 ms late, too
    fs::remove_all(g_dir / "Videos");
    std::vector<double> came;
    const double begun = g_t += 5;
    {
      fpv::Recorder r;
      const uint8_t opus[3] = {0xf8, 0xff, 0xfd};
      r.sound(opus, sizeof opus, begun - 0.01), r.toggle(false);
      for (double a = begun; g_t < begun + 60; g_t += 0.02) {
        r.frame(picture(0), g_t);
        for (; a < g_t; a += 0.02 * (1 + off)) {
          const double late = 0.005 * static_cast<double>(came.size() * 7 % 4);
          r.sound(opus, sizeof opus, a + late), came.push_back(a + late - begun);
        }
      }
    }
    const std::vector<double> at = files().size() == 1 ? sound_times(files()[0]) : std::vector<double>{};
    double most = 0, step = 0;
    for (size_t i = 250; i < std::min(at.size(), came.size()); i++)
      most = std::max(most, std::abs(at[i] - came[i])), step = std::max(step, std::abs(at[i] - at[i - 1] - 0.02));
    check(at.size() == came.size() && most < 0.035 && step < 0.002,
          "the sound's clock off by " + std::to_string(100 * off) + " %: " + std::to_string(at.size()) + " packets of " + std::to_string(came.size()) + ", at most " + std::to_string(1000 * most) + " ms off, a step by " + std::to_string(1000 * step) + " ms");
  }
  { // the disk: how long it has room for, said for a moment, and all the time once that is little; too little: it ends, the file whole, or does not begin
    fs::remove_all(g_dir / "Videos");
    g_t += 5;
    std::atomic<int64_t> free{1'000'000'000'000};
    fpv::Recorder r;
    r.room = [&] { return free.load(); };
    const auto go_on = [&](double seconds) { // (as fast as it writes them, so that the file is as large as it says)
      for (int i = 0; i < seconds * 10; i++) {
        video(r, 0, 5, false);
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
    };
    r.toggle(false), go_on(6);
    check(r.on() && r.state().left.empty(), "no word on the room before it is known how large it gets");
    go_on(10);
    check(r.state().left.ends_with(" h left") && !r.state().low, "a large disk: " + r.state().left);
    const double rate = static_cast<double>(fs::file_size(files()[0])) / 16;
    free = 200'000'000 + static_cast<int64_t>(rate * 200), go_on(4);
    const fpv::Recorder::State s = r.state();
    check(s.low && (s.left == "3 min left" || s.left == "2 min left" || s.left == "4 min left"), "a nearly full one: " + s.left);
    free = -1, go_on(4);
    check(r.on(), "room that cannot be known ends nothing");
    free = 199'000'000, go_on(4);
    check(wait_for([&] { return r.state().said.find("full") != std::string::npos; }) && !r.on() && r.state().left.empty(), "a full one: " + r.state().said);
    const size_t n = files().size() == 1 ? pictures_in(files()[0]) : 0;
    check(n > 1000, "its file has what there was: " + std::to_string(n) + " pictures");
    r.toggle(false), go_on(1);
    check(wait_for([&] { return !r.on(); }) && files().size() == 1, "none is begun on it: " + r.state().said);
    free = 1'000'000'000'000, r.toggle(false), go_on(1);
    check(r.on() && files().size() == 2, "room again: the next one is");
  }
  fs::remove_all(g_dir);
  return g_fail > 0;
}
