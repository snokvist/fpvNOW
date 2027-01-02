// SPDX-License-Identifier: GPL-2.0-only
// Records what is watched to Videos/fpvNOW (Matroska, H.265), without fpvNOW's own figures. Digital video and its sound
// are saved as they came; analog video is encoded on the graphics chip, on a small board by its own encoder (mpp.h), and so is Sim's
// picture there. All is timed by when it came. What gives the pictures never waits: they are queued, and written on a thread of the
// recorder's own.
#pragma once
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "../external/waybeam-now/include/now/h265_depay.h"
#include "sound_pace.h"

typedef struct _GstElement GstElement;

namespace fpv {

struct Overlay;
struct GpuFrame;
class MppEncoder;

class Recorder {
public:
  explicit Recorder(uint64_t most = 0); // most: bytes in a file, then it goes on in the next one (0: what the disk can take)
  ~Recorder(); // (ends the file)
  void say(const std::string &what); // where its state is shown, for some seconds
  void toggle(bool wide); // begins a recording, or ends it (wide: analog's shape, 16:9 not 4:3)
  void end();             // ... ends it, if there is one
  bool on() const;
  // Any thread; nothing while it is off. t: when it came (system clock)
  void frame(const now::AccessUnit &au, double t);         // digital: a frame
  void sound(const uint8_t *opus, size_t n, double t);     // ... a packet of its sound (20 ms)
  void samples(const int16_t *s, size_t n, double t, int rate = 0); // analog: a block of its sound (0: FmSound's); Sim: of the game's
  void picture(std::vector<uint8_t> rgbx, int width, int height, double t); // analog: a whole field
  // ... or in a buffer of the display's or the game's (Sim), as it is, where takes_buffers(): a small board. Null: one there was no room for
  void picture(std::shared_ptr<GpuFrame> f, double t);
  static bool takes_buffers();
  struct State {
    std::string clock; // "0:12": the file so far; "": not recording
    std::string left; // "42 min left": what the disk has room for, for some seconds once that is known, and as it gets
    bool low = false; // ... little
    std::string said; // where it was saved, or what went wrong: for a few seconds
  };
  State state() const;
  std::function<int64_t()> room; // (a test's) bytes free on its disk, -1: not known; none: as it is

private:
  struct Item {
    enum class Kind { Frame, Sound, Picture, End } kind;
    std::vector<uint8_t> data;
    double t = 0;
    std::string format; // a frame with the stream's parameters: those; a picture: its size. Another: a new file
    bool damaged = false;
    int width = 0, height = 0, rate = 0; // (rate: samples a second, of sound that is not encoded yet; a picture's: of the last before it)
    double sound_at = 0; // a picture: when that came
    size_t sound_size = 0; // ... and its bytes
    std::shared_ptr<GpuFrame> gpu = {}; // in place of data
    bool game = false; // sound by a clock of its own, the sound card's
  };
  void add(Item i);
  void run();
  void write(Item &i);
  bool open(const Item &first, std::string &why);
  void close();
  void give_up(const std::string &why); // (the recording ended, by itself)
  bool jumped(double t) const { return t < _last - 1 || t > _last + 60; }
  bool full() const;
  bool look_for_room(double t);
  void silence(double until);
  void push_sound(std::vector<uint8_t> piece, double later = 0);
  void push_game(const Item &i, double at);
  bool stopping() const;

  mutable std::mutex _m; // what follows
  std::condition_variable _cv;
  std::deque<Item> _queue;
  size_t _bytes = 0; // in it
  bool _on = false, _wide = false, _stop = false;
  double _began = 0;    // the file's first picture (0: none yet)
  double _sound_at = 0; // the last packet of sound, recorded or not
  int _sound_rate = 0;  // ... its rate
  size_t _sound_size = 0; // ... and bytes
  std::string _said;
  double _said_at = 0;
  bool _gaps = false; // no room for some of it
  double _left = -1;  // the disk has room for so many seconds more; -1: not known yet
  double _left_at = 0; // since when this recording knows it (steady_s)
  // _thread's: the file
  GstElement *_pipe = nullptr, *_video = nullptr, *_sound = nullptr;
  std::shared_ptr<MppEncoder> _encoder; // (a small board's; else the pipeline has one)
  std::string _path, _format;
  const uint64_t _given;               // (the constructor's)
  uint64_t _most = 0;                  // this file's (0: no limit)
  double _looked = 0, _rate = 0;       // for room, last (a picture's time); bytes a second, once there is enough to tell
  bool _some = false;                  // a picture was encoded for this file
  double _ready = 0;                   // a small board: when its encoder was (system clock)
  double _t0 = 0, _last = 0;           // its first picture, its last
  bool _had_sound = false;             // this recording's file before had sound: so has the next, which can begin before the sound is back
  std::vector<uint8_t> _silence;       // a piece of its sound without any
  double _piece = 0;                   // ... how long one is (s)
  int _rate_in = 0;                    // ... its samples a second, not encoded yet
  double _marked = 0, _sound_next = 0; // the last frame marked as one to start from; where its sound is (from _t0)
  SoundPace _pace;                     // a game's sound made to keep to its times
  std::atomic<uint64_t> _mark{0};      // ... that frame's time stamp
  std::thread _thread;
};

void show_recording(Overlay &o, const Recorder::State &r); // on the picture and in the menu

} // namespace fpv
