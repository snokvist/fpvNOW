// SPDX-License-Identifier: GPL-2.0-only
#include "recorder.h"

#include <fcntl.h>
#include <gst/app/gstappsrc.h>
#include <gst/gst.h>
#include <linux/magic.h>
#include <pthread.h>
#include <sys/vfs.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <utility>

#include "decode.h"
#include "fm_sound.h"
#include "gpu_frame.h"
#include "h265.h"
#include "mpp.h"
#include "window.h"

namespace fpv {
namespace {

constexpr size_t kRoom = 256 << 20; // waiting to be written, at most (analog: 3 s; digital: minutes)
constexpr uint64_t kFatMost = 4'000'000'000; // FAT takes 4.29 GB a file: with room for what is under way, and the index
constexpr double kJitterS = 0.06;   // sound this far from its place: a gap (or late, and what is in its place stays)
// A camera's clock for its sound can be off by 1 % (MEASURED with one: 0.75 %): digital sound's times follow when it comes, so gently that how unevenly
// it comes is not heard: each packet by this part of what it is off, and by at most 2 % of its length
constexpr double kFollow = 0.01, kFollowMost = 0.0004;
// A game's is the sound card's clock: off by 0.01 % or so, with no sound device by 0.6 % (MEASURED). Each block made longer or shorter by this part of what it
// is off, at most by this much of itself
constexpr double kPace = 0.01, kPaceMost = 0.01;
constexpr double kBehindS = 0.2;    // no sound for this long: silence, as the file's writer waits for both (analog's pictures
                                    // meanwhile: 17 MB, well under what write() waits at)
constexpr double kOldS = 0.08;       // Sim's own picture, this old: the game soon draws into it again (it has eight: 117 ms with NTSC)
constexpr double kStartS = 0.05;     // ... and a little board's encoder that took less to start: nothing is missing yet
constexpr double kPacketS = 0.02;    // digital sound: a packet
constexpr double kMarkS = 2;        // the places to start from (seeking) marked here: this far apart (h265parse marks a stream's own)

constexpr int64_t kLeast = 200'000'000; // free on the disk: with less a recording ends, its file whole, and the system still has some
constexpr double kRateS = 10, kLowS = 300; // how large it gets is known after so long; room for less than this: said all the time

std::string folder() {
  const char *videos = g_get_user_special_dir(G_USER_DIRECTORY_VIDEOS), *home = std::getenv("HOME");
  return (videos ? std::string(videos) : std::string(home ? home : ".") + "/Videos") + "/fpvNOW";
}

std::string new_file() {
  const std::string dir = folder();
  std::error_code ec;
  std::filesystem::create_directories(dir, ec); // (failed: so does the file)
  const time_t now = time(nullptr);
  tm local{};
  localtime_r(&now, &local);
  char name[32];
  std::strftime(name, sizeof name, "/%Y-%m-%d %H-%M-%S", &local);
  std::string path = dir + name + ".mkv";
  for (int i = 2; std::filesystem::exists(path, ec); i++)
    path = dir + name + " " + std::to_string(i) + ".mkv";
  return path;
}

int64_t disk_room() {
  std::error_code ec;
  std::filesystem::create_directories(folder(), ec);
  const auto s = std::filesystem::space(folder(), ec);
  return ec ? -1 : static_cast<int64_t>(s.available);
}

std::string span(double s) {
  const int min = static_cast<int>(s / 60);
  return min < 1 ? "under 1 min" : min < 100 ? std::to_string(min) + " min" : std::to_string(min / 60) + " h";
}

GstBuffer *buffer(std::vector<uint8_t> data, double at) { // (kept, not copied)
  auto *v = new std::vector<uint8_t>(std::move(data));
  GstBuffer *b = gst_buffer_new_wrapped_full(GST_MEMORY_FLAG_READONLY, v->data(), v->size(), 0, v->size(), v, [](gpointer p) { delete static_cast<std::vector<uint8_t> *>(p); });
  GST_BUFFER_PTS(b) = GST_BUFFER_DTS(b) = static_cast<GstClockTime>(std::max(0., at) * GST_SECOND);
  return b;
}

} // namespace

Recorder::Recorder(uint64_t most) : _given(most) { _thread = std::thread(&Recorder::run, this); }

Recorder::~Recorder() {
  {
    std::lock_guard l(_m);
    _stop = true;
  }
  _cv.notify_one();
  _thread.join();
}

void Recorder::toggle(bool wide) {
  if (on())
    return end();
  std::lock_guard l(_m);
  _on = true, _wide = wide, _began = 0, _left = -1, _said.clear();
}

void Recorder::end() {
  std::lock_guard l(_m);
  if (!_on)
    return;
  _on = false;
  _queue.push_back({.kind = Item::Kind::End, .data = {}, .format = {}});
  _cv.notify_one();
}

bool Recorder::on() const {
  std::lock_guard l(_m);
  return _on;
}

Recorder::State Recorder::state() const {
  std::lock_guard l(_m);
  const double now = now_s();
  const int s = _began > 0 ? std::max(0, static_cast<int>(now - _began)) : 0;
  char clock[16];
  std::snprintf(clock, sizeof clock, "%d:%02d", s / 60, s % 60);
  const bool low = _on && _left >= 0 && _left < kLowS;
  return {_on ? clock : "", low || (_on && _left >= 0 && steady_s() - _left_at < 6) ? span(_left) + " left" : "", low, steady_s() - _said_at < 6 ? _said : ""};
}

void Recorder::say(const std::string &what) {
  std::fprintf(stderr, "recording: %s\n", what.c_str());
  std::lock_guard l(_m);
  _said = what, _said_at = steady_s();
}

void Recorder::add(Item i) {
  std::lock_guard l(_m);
  if (i.kind == Item::Kind::Sound)
    _sound_at = i.t, _sound_rate = i.rate, _sound_size = i.data.size();
  else
    i.sound_at = _sound_at, i.rate = _sound_rate, i.sound_size = _sound_size;
  if (!_on)
    return;
  if (_bytes + i.data.size() > kRoom) { // (a disk that does not keep up)
    _gaps = true;
    return;
  }
  _bytes += i.data.size();
  _queue.push_back(std::move(i));
  _cv.notify_one();
}

void Recorder::frame(const now::AccessUnit &au, double t) {
  if (on())
    add({.kind = Item::Kind::Frame, .data = au.data, .t = t, .format = {au.sps.begin(), au.sps.end()}, .damaged = au.damaged});
}

void Recorder::sound(const uint8_t *opus, size_t n, double t) {
  add({.kind = Item::Kind::Sound, .data = {opus, opus + n}, .t = t, .format = {}});
}

void Recorder::samples(const int16_t *s, size_t n, double t, int rate) {
  const auto *p = reinterpret_cast<const uint8_t *>(s);
  add({.kind = Item::Kind::Sound, .data = {p, p + 2 * n}, .t = t, .format = {}, .rate = rate ? rate : FmSound::kRate, .game = rate != 0});
}

void Recorder::picture(std::vector<uint8_t> rgbx, int width, int height, double t) {
  add({.kind = Item::Kind::Picture, .data = std::move(rgbx), .t = t, .format = std::to_string(width) + "x" + std::to_string(height),
       .width = width, .height = height});
}

void Recorder::picture(std::shared_ptr<GpuFrame> f, double t) {
  if (!on())
    return;
  if (!f) {
    std::lock_guard l(_m);
    _gaps = true;
    return;
  }
  const int w = f->width, h = f->height;
  add({.kind = Item::Kind::Picture, .data = {}, .t = t, .format = std::to_string(w) + "x" + std::to_string(h) + ", " + std::to_string(f->stride) + ", " + std::to_string(f->format),
       .width = w, .height = h, .gpu = std::move(f)});
}

bool Recorder::takes_buffers() {
#ifdef FPVNOW_MPP
  return MppEncoder::there();
#else
  return false;
#endif
}

void Recorder::run() {
  pthread_setname_np(pthread_self(), "recorder");
  std::unique_lock l(_m);
  for (;;) {
    _cv.wait(l, [&] { return _stop || !_queue.empty(); });
    if (_queue.empty())
      break;
    {
      Item i = std::move(_queue.front());
      _queue.pop_front();
      _bytes -= i.data.size();
      l.unlock();
      if (i.kind != Item::Kind::End) {
        write(i);
      } else {
        if (_pipe)
          close();
        else
          say("Nothing recorded: no picture came");
        _had_sound = false, _rate = 0;
      }
    }
    l.lock();
  }
  l.unlock();
  if (_pipe)
    close();
}

void Recorder::write(Item &i) {
  std::string why;
  if (i.kind != Item::Kind::Sound) {
    // Other parameters or another size, a clock that was set, no picture for a minute, or a full file: a file of its own
    if (_pipe && ((!i.format.empty() && (i.format != _format || (!i.damaged && full()))) || jumped(i.t)))
      close();
    if (!_pipe && (i.format.empty() || i.damaged)) // (digital: it begins at the stream's parameters, a few times a second)
      return;
    if (!_pipe) {
      if (!open(i, why))
        return give_up(why);
      _ready = now_s();
    }
    // In a buffer, those from before the encoder was there are few, with a hole after them: the file begins with the first one after that
    if (i.gpu && !_some) {
      if (i.t < _ready - kStartS) {
        _last = i.t;
        return;
      }
      _t0 = i.t;
      std::lock_guard l(_m);
      _gaps = false, _began = i.t;
    }
  }
  if (!_pipe)
    return;
  if (!look_for_room(i.t))
    return give_up("the disk is full. What there is so far is saved");
  // What the disk or the encoder has not taken yet stays here (then in the queue: kRoom)
  while ((why = bus_error(_pipe)).empty() && gst_app_src_get_current_level_bytes(GST_APP_SRC(_video)) > (32 << 20) && !stopping())
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  if (!why.empty())
    return give_up(why);
  const double at = i.t - _t0;
  if (i.kind == Item::Kind::Sound) {
    if (_sound && i.rate != _rate_in) // (the game's, on another loudspeaker: the next picture begins another file)
      return close();
    if (!_sound || (_encoder && !_some) || jumped(i.t) || at < _sound_next - kJitterS) // (jumped: the next picture begins another file)
      return;
    if (at > _sound_next + kJitterS)
      silence(at);
    if (i.game)
      return push_game(i, at);
    push_sound(std::move(i.data), _piece == kPacketS ? std::clamp(kFollow * (at - _sound_next), -kFollowMost, kFollowMost) : 0);
    return;
  }
  if (_last > 0 && i.t <= _last)
    return;
  _last = i.t;
  if (_sound)
    silence(at - kBehindS);
#ifdef FPVNOW_MPP
  if (_encoder) {
    if (i.gpu && i.gpu->reused && now_s() - i.t > kOldS)
      return picture(nullptr, 0);
    std::vector<uint8_t> coded;
    if (!(i.gpu ? _encoder->encode(*i.gpu, coded, why) : _encoder->encode(i.data.data(), coded, why)))
      return give_up(why);
    i.data = std::move(coded), i.gpu.reset(), _some = true;
  }
#endif
  GstBuffer *b = buffer(std::move(i.data), at);
  if (i.kind == Item::Kind::Frame && !i.format.empty() && !i.damaged && i.t >= _marked + kMarkS)
    _marked = i.t, _mark = GST_BUFFER_PTS(b);
  gst_app_src_push_buffer(GST_APP_SRC(_video), b);
}

bool Recorder::full() const {
  std::error_code ec;
  const auto size = _most ? std::filesystem::file_size(_path, ec) : 0;
  return !ec && size > _most;
}

// Every 2 s: false: there is too little to go on. Else how long it will last, by how large the file has got
bool Recorder::look_for_room(double t) {
  if (std::abs(t - _looked) < 2)
    return true;
  _looked = t;
  const int64_t free = room ? room() : disk_room();
  if (free < 0)
    return true;
  if (free < kLeast)
    return false;
  std::error_code ec;
  if (const auto size = std::filesystem::file_size(_path, ec); !ec && size > 0 && _last - _t0 >= kRateS)
    _rate = static_cast<double>(size) / (_last - _t0);
  if (_rate <= 0)
    return true;
  const double left = static_cast<double>(free - kLeast) / _rate;
  std::lock_guard l(_m);
  if (_left < 0)
    _left_at = steady_s();
  _left = left;
  return true;
}

void Recorder::silence(double until) {
  while (_sound_next + _piece <= until)
    push_sound(_silence);
}

void Recorder::push_game(const Item &i, double at) {
  const size_t n = i.data.size() / 2;
  const std::vector<int16_t> s = _pace.longer(reinterpret_cast<const int16_t *>(i.data.data()), n, std::clamp(kPace * (at - _sound_next) / _piece, -kPaceMost, kPaceMost));
  const auto *p = reinterpret_cast<const uint8_t *>(s.data());
  push_sound({p, p + 2 * s.size()}, (static_cast<double>(s.size()) - static_cast<double>(n)) / i.rate);
}

// The pieces one after another, however unevenly they came (later: the next one, by so much)
void Recorder::push_sound(std::vector<uint8_t> piece, double later) {
  GstBuffer *b = buffer(std::move(piece), _sound_next);
  GST_BUFFER_DURATION(b) = static_cast<GstClockTime>((_piece + (_rate_in ? later : 0)) * GST_SECOND);
  gst_app_src_push_buffer(GST_APP_SRC(_sound), b);
  _sound_next += _piece + later;
}

bool Recorder::open(const Item &first, std::string &why) {
  const bool raw = first.kind == Item::Kind::Picture;
  const int rate = first.rate;
  const size_t block = first.sound_size;
  // (digital's, just before Analog or Sim: not this picture's, and it has no rate)
  const bool sound = (_had_sound || first.t - first.sound_at < 1) && (!raw || rate > 0);
  bool wide;
  {
    std::lock_guard l(_m);
    wide = _wide;
  }
  const int fps = first.height > 500 ? 50 : 60, aw = wide ? 16 : 4, ah = wide ? 9 : 3; // (analog, and Sim. PAL: 576 lines; NTSC: 484)
#ifdef FPVNOW_MPP
  if (raw && MppEncoder::there()) {
    const MppEncoder::Shape s{first.width, first.height, first.gpu ? first.gpu->stride : static_cast<uint32_t>(first.width) * 4, first.gpu ? first.gpu->format : kXbgr, fps};
    if (_encoder = MppEncoder::open(s, why); !_encoder)
      return false;
  }
#endif
  if (first.gpu && !_encoder)
    return why = "Sim's picture is not recorded here", false;
  const bool encodes = raw && !_encoder; // (the pipeline does)
  try {
    if (!find_element(encodes ? "vah265enc" : "h265parse")) // (GStreamer started: what decodes need not have done it)
      return why = encodes ? "this graphics chip has no H.265 encoder" : "GStreamer's h265parse is missing", false;
  } catch (const std::exception &e) {
    return why = e.what(), false;
  }
  if (const int64_t free = room ? room() : disk_room(); free >= 0 && free < kLeast)
    return why = "the disk is full", false;
  std::string p = "appsrc name=video format=time block=false max-bytes=0 caps=";
  const std::string shape = ",width=" + std::to_string(first.width) + ",height=" + std::to_string(first.height) + ",framerate=" + std::to_string(fps) +
                            "/1,pixel-aspect-ratio=" + std::to_string(aw * first.height) + "/" + std::to_string(ah * first.width);
  if (encodes) {
    p += "video/x-raw,format=RGBx" + shape + " ! vapostproc ! video/x-raw(memory:VAMemory),format=NV12 ! vah265enc rate-control=vbr bitrate=8000 b-frames=0 key-int-max=" + std::to_string(2 * fps) + " ! h265parse";
  } else {
    p += "video/x-h265,stream-format=byte-stream,alignment=au" + (raw ? shape : "") + " ! h265parse name=parse";
  }
  p += " ! matroskamux name=mux writing-app=fpvNOW ! filesink name=file";
  if (sound)
    p += "  appsrc name=sound format=time block=false max-bytes=0 caps=" +
         (raw ? "audio/x-raw,format=S16LE,layout=interleaved,channels=1,rate=" + std::to_string(rate) + " ! audioresample ! audio/x-raw,rate=48000 ! opusenc complexity=" + std::string(_encoder ? "3" : "10") // (a small board: a tenth of a core less)
              : std::string("audio/x-opus,rate=48000,channels=1,channel-mapping-family=0")) +
         " ! mux.audio_0";
  GError *e = nullptr;
  _pipe = gst_parse_launch(p.c_str(), &e);
  if (e)
    why = e->message;
  g_clear_error(&e);
  if (_pipe && why.empty()) {
    _path = new_file();
    GstElement *file = gst_bin_get_by_name(GST_BIN(_pipe), "file");
    g_object_set(file, "location", _path.c_str(), nullptr);
    gst_object_unref(file);
    if (gst_element_set_state(_pipe, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE) {
      why = bus_error(_pipe);
      if (why.empty())
        why = "it did not start";
    }
  }
  if (!why.empty()) {
    if (_pipe)
      gst_element_set_state(_pipe, GST_STATE_NULL), gst_object_unref(_pipe);
    _pipe = nullptr;
    return false;
  }
  _looked = first.t;
  _video = gst_bin_get_by_name(GST_BIN(_pipe), "video");
  _sound = sound ? gst_bin_get_by_name(GST_BIN(_pipe), "sound") : nullptr;
  _had_sound = sound;
  if (!raw) { // some cameras' streams have no frame that says a player can start there: those marked say so
    GstElement *parse = gst_bin_get_by_name(GST_BIN(_pipe), "parse");
    GstPad *pad = gst_element_get_static_pad(parse, "src");
    gst_pad_add_probe(
        pad, GST_PAD_PROBE_TYPE_BUFFER,
        [](GstPad *, GstPadProbeInfo *info, gpointer mark) {
          GstBuffer *b = GST_PAD_PROBE_INFO_BUFFER(info);
          if (GST_BUFFER_PTS(b) == *static_cast<std::atomic<uint64_t> *>(mark)) {
            info->data = b = gst_buffer_make_writable(b);
            GST_BUFFER_FLAG_UNSET(b, GST_BUFFER_FLAG_DELTA_UNIT);
          }
          return GST_PAD_PROBE_OK;
        },
        &_mark, nullptr);
    gst_object_unref(pad);
    gst_object_unref(parse);
  }
  struct statfs disk {};
  _most = _given ? _given : statfs(_path.c_str(), &disk) == 0 && disk.f_type == MSDOS_SUPER_MAGIC ? kFatMost : 0;
  _piece = raw && sound ? static_cast<double>(block / 2) / rate : kPacketS, _rate_in = raw ? rate : 0;
  _silence = raw ? std::vector<uint8_t>(block) : std::vector<uint8_t>{0xf8, 0xff, 0xfe}; // (Opus: 20 ms of nothing)
  _format = first.format, _t0 = first.t, _last = 0, _some = false, _marked = 0, _sound_next = 0, _pace = {};
  std::lock_guard l(_m);
  _began = first.t;
  return true;
}

// The file whole: its index is written
void Recorder::close() {
  std::string why = bus_error(_pipe);
  if (why.empty()) {
    if (_sound && _sound_next <= 0) // (its writer never ends where a track has nothing)
      push_sound(_silence);
    gst_app_src_end_of_stream(GST_APP_SRC(_video));
    if (_sound)
      gst_app_src_end_of_stream(GST_APP_SRC(_sound));
    why = bus_error(_pipe, 5);
  }
  gst_element_set_state(_pipe, GST_STATE_NULL);
  gst_object_unref(_video);
  if (_sound)
    gst_object_unref(_sound);
  gst_object_unref(_pipe);
  const bool none = _encoder && !_some;
  _pipe = _video = _sound = nullptr, _encoder.reset();
  bool gaps;
  {
    std::lock_guard l(_m);
    gaps = std::exchange(_gaps, false), _began = 0;
  }
  if (std::error_code ec; std::filesystem::file_size(_path, ec) == 0 || ec || none) { // (it never got going)
    std::filesystem::remove(_path, ec);
    return say("Nothing recorded" + (why.empty() ? "" : ": " + why));
  }
  for (const std::string &p : {_path, std::filesystem::path(_path).parent_path().string()}) // (on the disk before it is said: a small board is switched off by its plug)
    if (const int fd = ::open(p.c_str(), O_RDONLY | O_CLOEXEC); fd >= 0)
      fsync(fd), ::close(fd);
  const char *home = std::getenv("HOME");
  say("Saved " + (home && _path.rfind(home, 0) == 0 ? "~" + _path.substr(std::string(home).size()) : _path) + (why.empty() ? "" : ", not whole: " + why) + (gaps ? ", with gaps: it did not keep up" : ""));
}

void Recorder::give_up(const std::string &why) {
  std::deque<Item> left; // (freed without the lock: it can be a lot)
  {
    std::lock_guard l(_m);
    _on = false;
    left.swap(_queue), _bytes = 0;
  }
  if (_pipe)
    close();
  _encoder.reset(); // (one that was there, and no file)
  _had_sound = false, _rate = 0;
  say("Recording stopped: " + why); // (over what close() said)
}

bool Recorder::stopping() const {
  std::lock_guard l(_m);
  return _stop;
}

void show_recording(Overlay &o, const Recorder::State &r) {
  o.recording = o.menu.recording = r.clock;
  if (!r.left.empty())
    o.recording += " \xc2\xb7 " + r.left;
  if (r.low)
    o.menu.detail = "The disk is nearly full: " + r.left;
  if (!r.said.empty())
    o.status = o.menu.detail = r.said;
}

} // namespace fpv
