// SPDX-License-Identifier: GPL-2.0-only
// Recording on a small board: the recorder with the board's encoder (src/mpp.cpp), which a stand-in gives (fake_mpp.cpp). Analog's pictures
// go on to the display's layer and are recorded beside it, whole ones only; Sim's are taken in their own buffers, but not once they are old; an
// encoder that fails ends the recording with its file whole; one for which there is no file goes; nothing of the library's is left afterwards. A game's sound, sent by its link, is in the file with its pictures. (Skipped where GStreamer has no Matroska writer.)
#include <dlfcn.h>
#include <gst/app/gstappsink.h>
#include <gst/gst.h>
#include <sys/mman.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

#include "../src/decode.h"
#include "../src/gpu_frame.h"
#include "../src/mpp_api.h"
#include "../src/picture_layer.h"
#include "../sim/link.h"
#include "../src/recorder.h"
#include "../src/sim_card.h"
#include "../src/sound.h"

namespace fs = std::filesystem;

namespace {

int g_fail = 0;
void check(bool ok, const std::string &what) {
  std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
  g_fail += !ok;
}
int ask(const char *of, int what) { return reinterpret_cast<int (*)(int)>(dlsym(dlopen(FPVNOW_MPP_LIBRARY, RTLD_NOW), of))(what); }
enum { Pictures, First, Stride, Format, Width, Height, Fps, Last };
int had(int what) { return ask("fake_had", what); }

bool wait_for(const auto &what) { // (20 s: the computer can be busy)
  for (int i = 0; i < 2000 && !what(); i++)
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  return what();
}
fs::path g_dir;
// How many pictures are in the one file there is, which is then removed (-1: not one file)
int recorded() {
  std::vector<fs::path> v;
  std::error_code ec;
  for (const auto &e : fs::directory_iterator(g_dir / "Videos/fpvNOW", ec))
    v.push_back(e.path());
  if (v.size() != 1)
    return -1;
  std::ifstream f(v[0], std::ios::binary);
  const std::string s{std::istreambuf_iterator<char>(f), {}}, slice("\x28\x01\xac\x1a\xe0\xf0\x6b\x10\xcf\xfe\x26\x13\x58\x57\x3b\x47\x9f\x80", 18);
  int n = 0;
  for (size_t at = 0; (at = s.find(slice, at)) != std::string::npos; at++)
    n++;
  return fs::remove(v[0]), n;
}

// The sound in the one file there is: its tone (Hz, by where it goes through nothing), its loudest sample, and the longest it is silent (s); the ends left out
std::tuple<double, double, double> tone() {
  GstElement *pipe = gst_parse_launch("filesrc name=f ! matroskademux name=d  d.audio_0 ! queue max-size-time=0 max-size-bytes=0 max-size-buffers=0 ! opusdec ! audioconvert ! audio/x-raw,format=S16LE,channels=1,rate=48000 ! appsink name=s sync=false  "
                                      "d.video_0 ! queue max-size-time=0 max-size-bytes=0 max-size-buffers=0 ! fakesink sync=false async=false", nullptr);
  GstElement *f = gst_bin_get_by_name(GST_BIN(pipe), "f"), *sink = gst_bin_get_by_name(GST_BIN(pipe), "s");
  g_object_set(f, "location", fs::directory_iterator(g_dir / "Videos/fpvNOW")->path().c_str(), nullptr);
  gst_element_set_state(pipe, GST_STATE_PLAYING);
  std::vector<int16_t> s;
  while (GstSample *x = gst_app_sink_try_pull_sample(GST_APP_SINK(sink), 5 * GST_SECOND)) {
    GstMapInfo m;
    gst_buffer_map(gst_sample_get_buffer(x), &m, GST_MAP_READ);
    s.insert(s.end(), reinterpret_cast<const int16_t *>(m.data), reinterpret_cast<const int16_t *>(m.data + m.size));
    gst_buffer_unmap(gst_sample_get_buffer(x), &m), gst_sample_unref(x);
  }
  gst_element_set_state(pipe, GST_STATE_NULL);
  gst_object_unref(f), gst_object_unref(sink), gst_object_unref(pipe);
  if (s.size() < 48000)
    return {0, 0, 1e9};
  int up = 0, most = 0, still = 0, longest = 0;
  const size_t from = 9600, to = s.size() - 9600;
  for (size_t i = from; i < to; i++) {
    up += s[i - 1] < 0 && s[i] >= 0, most = std::max(most, std::abs(s[i]));
    longest = std::max(longest, still = std::abs(s[i]) < 300 ? still + 1 : 0);
  }
  return {up / (static_cast<double>(to - from) / 48000), most / 32768., longest / 48000.};
}

struct Layer : fpv::PictureLayer { // (as the display's: one buffer here, lent whole)
  static constexpr size_t kSize = 720 * 4 * 576;
  int fd = memfd_create("layer", MFD_CLOEXEC);
  uint8_t *px = ftruncate(fd, kSize) == 0 ? static_cast<uint8_t *>(mmap(nullptr, kSize, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0)) : nullptr;
  int shown = 0;
  bool room = true; // to lend it
  std::vector<std::weak_ptr<fpv::GpuFrame>> lent;
  ~Layer() override { munmap(px, kSize), close(fd); }
  uint8_t *back(int, int) override { return std::memset(px, 0, kSize), px; }
  void done(uint64_t, double, double, double) override { shown++; }
  std::shared_ptr<fpv::GpuFrame> lend() override {
    std::erase_if(lent, [](const auto &x) { return x.expired(); });
    if (!room || lent.size() >= 4)
      return nullptr;
    auto f = std::make_shared<fpv::GpuFrame>();
    f->fd = fd, f->width = 720, f->height = 576, f->stride = 720 * 4, f->format = fpv::kXbgr, f->square = false;
    lent.push_back(f);
    return f;
  }
};

} // namespace

int main(int argc, char **argv) {
  char tmp[] = "/tmp/record_mpp_test.XXXXXX";
  if (!mkdtemp(tmp))
    return 1;
  g_dir = tmp;
  setenv("HOME", tmp, 1), setenv("XDG_CONFIG_HOME", tmp, 1);
  gst_init(&argc, &argv);
  for (const char *e : {"matroskamux", "h265parse", "filesink", "opusenc", "opusdec"})
    if (GstElementFactory *f = gst_element_factory_find(e); !f) {
      std::printf("no %s here: skipped\n", e), fs::remove_all(g_dir);
      return 77;
    } else {
      gst_object_unref(f);
    }
  {
    fpv::Sound sound;
    fpv::Recorder rec;
    { // analog, in strips, as a small board has it
      fpv::Picture pic(1, true, rec, sound);
      Layer layer;
      pic.set_layer(&layer);
      constexpr int kW = 720, kH = 576;
      std::vector<uint8_t> px(static_cast<size_t>(kW) * kH * 4);
      const std::vector<float> q(kH, 20.f);
      int whole = 0; // given to it with every strip
      const auto field = [&](int n, int missing = -1) { // (each of another grey, its last strip 100 brighter; missing: one strip that does not come)
        std::fill(px.begin(), px.end(), static_cast<uint8_t>(n));
        std::fill(px.end() - kW * 32 * 4, px.end(), static_cast<uint8_t>(n + 100));
        kp::Frame f{};
        f.width = kW, f.height = kH, f.data = px.data();
        const double t = fpv::now_s();
        whole += missing < 0;
        for (int y = 0; y < kH; y += 32) {
          f.y0 = y, f.y1 = y + 32, f.times.t_first = t - 0.02, f.times.t_last = t;
          if (y / 32 != missing)
            pic.strip(0, f, q, false);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(15)); // (the merge takes two that are nearer than they can be for one)
      };
      const auto into = [&](int n) { // a field, and the encoder had it, however busy the computer is
        const int before = had(Pictures);
        field(n);
        return wait_for([&] { return had(Pictures) > before; });
      };
      int before = 0; // what the encoder had before this recording
      const auto begin = [&](int n) { // REC: until the encoder is there, and had one
        before = had(Pictures), rec.toggle(true);
        while (rec.on() && had(Pictures) == before)
          field(n);
        std::this_thread::sleep_for(std::chrono::milliseconds(100)); // (what was on its way)
      };
      for (int n = 1; n <= 5; n++)
        field(n);
      check(layer.shown == 5 && had(Pictures) == 0, "not recording: to the display only");
      begin(6);
      bool all = true;
      for (int n = 7; n <= 30; n++)
        all &= into(n);
      field(31, 3);
      all &= into(32);
      fpv::Field f;
      check(layer.shown == whole && layer.px[0] == 32 && layer.px[Layer::kSize - 1] == 132 && pic.take(f) && f.layered, "recording: the display's layer has them as before, but one with a strip missing");
      rec.end();
      check(wait_for([&] { return rec.state().said.starts_with("Saved"); }), rec.state().said);
      check(all && had(Pictures) - before >= 26 && had(First) == 32 && had(Last) == 132, "the encoder had each whole one: " + std::to_string(had(Pictures) - before));
      check(had(Width) == kW && had(Height) == kH && had(Stride) == kW * 4 && had(Format) == mpp::kRgba && had(Fps) == 50, "as R G B X, 50 a second");
      const int n = recorded();
      check(n == had(Pictures) - before, "and they are in the file: " + std::to_string(n));
      // the recorder behind: the screen goes on, and it is said
      begin(40), all = true;
      for (int k = 41; k < 50; k++)
        if (k != 45)
          all &= into(k);
        else
          layer.room = false, field(k), layer.room = true;
      rec.end();
      check(wait_for([&] { return rec.state().said.ends_with("keep up"); }) && all && layer.shown == whole && recorded() == had(Pictures) - before, "one that is not lent: " + rec.state().said);
      // an encoder that takes a while to start: the file begins when it is there, and has no hole
      ask("fake_slow", 200);
      before = had(Pictures), rec.toggle(true);
      int early = 0; // before it can be there
      const double began = fpv::steady_s();
      for (int k = 0; k < 40; k++) {
        early += fpv::steady_s() - began < 0.15;
        if (had(Pictures) > before)
          into(100 + k);
        else
          field(100 + k);
      }
      rec.end();
      ask("fake_slow", 0);
      check(wait_for([&] { return rec.state().said.starts_with("Saved"); }) && rec.state().said.ends_with(".mkv"), "a slow start: no hole");
      const int later = recorded();
      check(later > 0 && later == had(Pictures) - before && later <= 40 - early, "... " + std::to_string(later) + " of 40 pictures, 0.2 s after the key (" + std::to_string(early) + " came too early)");
      // with no layer (Fine lines): copied, in strips
      pic.set_layer(nullptr);
      begin(50), all = true;
      for (int k = 51; k < 60; k++)
        all &= into(k);
      rec.end();
      check(wait_for([&] { return rec.state().said.starts_with("Saved"); }), "without a layer: " + rec.state().said);
      const int first = had(First), last = had(Last), copied = recorded();
      check(all && first == 59 && last == 159 && copied == had(Pictures) - before, "... by a copy: " + std::to_string(copied) + ", the last is " + std::to_string(first) + ", and " + std::to_string(last) + " at its foot");
    }
    { // Sim's own pictures
      fpv::Picture pic(1, true, rec, sound);
      constexpr int kLines = 480, kStride = 736 * 4;
      const int fd = memfd_create("picture", MFD_CLOEXEC);
      check(ftruncate(fd, kStride * kLines) == 0, "a buffer");
      const int before = had(Pictures);
      const auto give = [&](uint8_t grey, double old, uint64_t modifier = 0) {
        check(pwrite(fd, &grey, 1, 0) == 1, "");
        auto f = std::make_shared<fpv::GpuFrame>();
        f->fd = fd, f->width = 720, f->height = kLines, f->stride = kStride, f->format = fpv::kXrgb, f->modifier = modifier, f->reused = true;
        pic.plain(f, fpv::now_s() - old);
      };
      std::printf("(Sim)\n");
      give(1, 0);
      check(had(Pictures) == before, "not recording: nothing");
      rec.toggle(false);
      for (int k = 0; k < 10; k++) {
        give(static_cast<uint8_t>(10 + k), 0);
        check(wait_for([&] { return had(Pictures) == before + 1 + k; }), "picture " + std::to_string(k));
      }
      check(had(First) == 19 && had(Stride) == kStride && had(Format) == mpp::kBgra && had(Height) == kLines && had(Fps) == 60, "in its own buffer, B G R X, with its own lines, 60 a second");
      std::this_thread::sleep_for(std::chrono::milliseconds(350));
      give(20, 0.2);
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
      check(had(Pictures) == before + 10 && rec.on(), "one that has waited is left out");
      give(0xee, 0);
      check(wait_for([&] { return !rec.on(); }) && wait_for([&] { return rec.state().said.starts_with("Recording stopped"); }), "an encoder that fails ends it");
      check(recorded() == 10, "its file has what there was");
      rec.toggle(false), give(1, 0), wait_for([&] { return had(First) == 1; }), give(0xef, 0);
      check(wait_for([&] { return !rec.on(); }) && wait_for([&] { return rec.state().said.starts_with("Recording stopped"); }) && recorded() == 1, "... also one that says nothing of it, and gives nothing");
      rec.toggle(false), give(1, 0, 1);
      check(wait_for([&] { return !rec.on(); }) && wait_for([&] { return rec.state().said.starts_with("Recording stopped"); }), "a picture not row by row: it does not begin");
      check(recorded() == -1, "... and leaves no file");
      rec.room = [] { return 1'000'000; };
      rec.toggle(false), give(1, 0);
      check(wait_for([&] { return !rec.on(); }) && wait_for([&] { return rec.state().said.find("full") != std::string::npos; }) && ask("fake_live", 0) == 0, "a full disk: it does not begin, and no encoder stays behind");
      rec.room = nullptr;
      const uint8_t opus[3] = {0xf8, 0xff, 0xfe};
      const int had_before = had(Pictures);
      rec.sound(opus, sizeof opus, fpv::now_s()), rec.toggle(false);
      for (int k = 0; k < 10; k++)
        give(static_cast<uint8_t>(30 + k), 0), wait_for([&] { return had(Pictures) == had_before + 1 + k; });
      rec.end();
      check(wait_for([&] { return rec.state().said.starts_with("Saved"); }) && recorded() == 10, "begun just after digital's sound: " + rec.state().said);
      close(fd);
    }
  }
  { // a game, by its link: its pictures and its sound, as its mixer gives it: 44100 a second, in lumps of a frame
    fpv::Sound sound;
    fpv::Recorder rec;
    fpv::Picture pic(1, true, rec, sound);
    const std::string socket = "@fpvnow-record-test-" + std::to_string(getpid());
    fpv::SimCard card(socket, true);
    auto rx = card.open(0, 20, {}, pic);
    sim::Link game("Game", sim::Transmitter::Standard::Pal, 5806e6, socket, sim::Link::Air{}, true);
    check(wait_for([&] { return game.connected() && card.game() == "Game"; }), "a game is there");
    std::array<int, sim::Buffers::kSlots> fds{};
    for (int &fd : fds)
      fd = memfd_create("picture", MFD_CLOEXEC), check(ftruncate(fd, 720 * 4 * 576) == 0, "");
    sim::Buffers what{};
    what.width = 720, what.height = 576, what.format = fpv::kXbgr, what.stride = 720 * 4;
    game.buffers(what, fds);
    size_t heard = 0;
    std::vector<float> lr(2 * 882);
    const auto frame = [&](int n) { // (a tone of 441 Hz at half of full, left only: a quarter)
      for (size_t i = 0; i < lr.size() / 2; i++, heard++)
        lr[2 * i] = 0.5f * static_cast<float>(std::sin(2 * M_PI * 441 / 44100 * static_cast<double>(heard)));
      game.wait_field(game.fields(), std::chrono::steady_clock::now() + std::chrono::milliseconds(100));
      game.sound(lr.data(), lr.size() / 2, 44100), game.finished(static_cast<uint32_t>(n) % sim::Buffers::kSlots);
    };
    for (int n = 0; n < 20; n++)
      frame(n);
    rec.toggle(false);
    for (int n = 0; n < 150; n++)
      frame(n);
    rec.end();
    check(wait_for([&] { return rec.state().said.starts_with("Saved"); }), "Sim with sound");
    const auto [rate, loud, gap] = tone();
    check(std::abs(rate - 441) < 3 && std::abs(loud - 0.25) < 0.02, "its sound is in the file: " + std::to_string(rate) + " Hz, " + std::to_string(loud) + " at the most");
    check(gap < 0.01, "without a hole: the longest silence " + std::to_string(1e3 * gap) + " ms");
    const int n = recorded();
    check(n >= 140, "... and its pictures: " + std::to_string(n) + " of 150");
    rx.reset();
    for (const int fd : fds)
      close(fd);
  }
  for (const double off : {-0.006, 0.006}) { // its sound card's clock is off by 0.6 %: no hole for that, and the sound stays with the pictures (30 s, as fast as they are taken)
    fpv::Recorder rec;
    size_t heard = 0;
    const double rate = 44100 * (1 + off), t0 = 1e9;
    std::vector<int16_t> s(441);
    const auto sound_until = [&](double t) {
      for (; static_cast<double>(heard + s.size()) / rate <= t; rec.samples(s.data(), s.size(), t0 + static_cast<double>(heard) / rate, 44100))
        for (int16_t &x : s)
          x = static_cast<int16_t>(16384 * std::sin(2 * M_PI * 400 * static_cast<double>(heard++) / rate));
    };
    sound_until(0.02), rec.toggle(false);
    for (int k = 1; k <= 1500; k++)
      sound_until(0.02 * k), rec.picture(std::vector<uint8_t>(64 * 64 * 4), 64, 64, t0 + 0.02 * k);
    rec.end();
    check(wait_for([&] { return rec.state().said.starts_with("Saved"); }), "a sound card off by " + std::to_string(100 * off) + " %: " + rec.state().said);
    const auto [hz, loud, gap] = tone();
    check(std::abs(hz - 400) < 0.3 && gap < 0.01 && loud < 0.55, "... " + std::to_string(hz) + " Hz, the longest silence " + std::to_string(1e3 * gap) + " ms");
    check(recorded() == 1500, "... with its pictures");
  }
  const auto files = [] { // ... and none is left
    std::error_code ec;
    int n = 0;
    for (const auto &e : fs::directory_iterator(g_dir / "Videos/fpvNOW", ec))
      n += e.file_size() > 0;
    return fs::remove_all(g_dir / "Videos/fpvNOW"), n;
  };
  { // another loudspeaker, of another rate, while it records: another file
    fpv::Recorder rec;
    for (int k = 0; k < 100; k++) {
      const int rate = k < 50 ? 44100 : 48000;
      const std::vector<int16_t> s(static_cast<size_t>(rate) / 50);
      rec.samples(s.data(), s.size(), 1e9 + 0.02 * k, rate);
      if (k == 0)
        rec.toggle(false);
      rec.picture(std::vector<uint8_t>(64 * 64 * 4), 64, 64, 1e9 + 0.02 * k + 0.01);
    }
  } // (the recorder's end is the files')
  const int two = files();
  check(two == 2, "another rate of its sound: " + std::to_string(two) + " files");
  { // no piece of its sound between its first picture and its end: a file all the same
    fpv::Recorder rec;
    const std::vector<int16_t> s(882);
    rec.samples(s.data(), s.size(), 2e9, 44100), rec.toggle(false), rec.picture(std::vector<uint8_t>(64 * 64 * 4), 64, 64, 2e9 + 0.01);
  }
  const int one = files();
  check(one == 1, "one picture, and no sound: " + std::to_string(one));
  check(ask("fake_live", 0) == 0 && ask("fake_live", 1) == 0 && ask("fake_live", 2) == 0 && ask("fake_live", 3) == 0 && ask("fake_live", 4) == 0, "nothing of the library's is left");
  fs::remove_all(g_dir);
  return g_fail > 0;
}
