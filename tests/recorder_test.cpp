// SPDX-License-Identifier: GPL-2.0-only
// The recorder (src/recorder.cpp) with digital video: a recording that goes on in a new file, as the stream's parameters
// changed, keeps its sound track also when the camera's sound comes back later than its picture. One that never had sound,
// and the next recording after one that had, have none. (Skipped where GStreamer has no Matroska writer.)
#include <gst/gst.h>

#include <algorithm>
#include <chrono>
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
  fs::remove_all(g_dir);
  return g_fail > 0;
}
