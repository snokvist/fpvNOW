// SPDX-License-Identifier: GPL-2.0-only
// The simulator's end: a Transmitter on a thread of its own, in real time, into the fpvNOW that listens (protocol.h); it is
// looked for until it is there, and again when it went. For a game: make one, then picture() for each frame and signal() as the
// quad flies, from any thread.
#pragma once
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "protocol.h"
#include "transmitter.h"

namespace sim {

struct Sticks { // the radio's, as last heard by fpvNOW: by a receiver on UART, or over the air
  bool heard = false;         // not (for half a second): the rest is worth nothing, the quad has to come down
  std::array<float, 16> ch{}; // -1 .. 1: roll, pitch, throttle, yaw, the arm switch, ..
  int dbm = 0, lq = 0;        // the receiver's signal, its link quality in %
  bool armed = false;         // by the same rule as fpvNOW's own
};

class Link {
public:
  // air: signal()'s two, asked for from the link's own thread each 0.4 ms of the stream (kBank); none: as signal() has them
  using Air = std::function<std::array<float, 2>()>;
  static constexpr double kBank = fpv::PciFeed::kBytes / 8 / fpv::PciFeed::kFs; // s
  // hz: the transmitter's channel, 5806e6. plain: no signal is made, the pictures go as they are (Video::Picture): buffers(), then finished() for each
  Link(std::string name, Transmitter::Standard s, double hz, std::string socket = kSocket, Air air = {}, bool plain = false);
  ~Link();
  void picture(const uint8_t *rgba, int width, int height); // copied; goes out from the next field on
  void picture(int width, int height, const std::function<void(uint8_t *)> &put); // the same, put there by the caller: a copy less
  // plain: the buffers that they come in, the graphics chip's (the fds stay the caller's: what is sent are copies of them), and each picture once it is in one
  // of them: the next one after the last, round and round. Any thread
  void buffers(const Buffers &what, const std::array<int, Buffers::kSlots> &fds);
  void finished(uint32_t slot);
  void signal(float cn_a_db, float cn_b_db) { _cn[0] = cn_a_db, _cn[1] = cn_b_db; } // at the receiver's two antennas (Transmitter::make)
  void channel(double hz) { _hz = hz; }
  // What the game plays, as it comes out of its mixer, for fpvNOW to record: left and right, -1 .. 1, one after the other. However much at a time, but at least ten
  // times a second. Any thread, one at a time. (Mixed to one channel; what is too loud is cut)
  void sound(const float *left_right, size_t frames, uint32_t rate);
  void wide(bool w) { _wide = w; } // the pictures are of a 16:9 camera, not of a 4:3 one: fpvNOW shows them so
  Sticks sticks() const; // as of now, any thread
  Sticks sticks(double at) const; // as of then: a time of steady_clock's, s, of the last quarter of a second. For a world whose steps are shorter than its frames
  uint64_t stick_packets() const { return _packets; } // so far
  bool connected() const { return _connected; }
  uint64_t fields() const { return _fields; } // whose picture has begun, so far: a game that draws one picture for each has none for nothing
  uint64_t wait_field(uint64_t was, std::chrono::steady_clock::time_point until); // until there are more than that, or then
  uint64_t late() const { return _late; }     // how often it fell behind real time and left out what it had missed
  std::string problem() const;                // why fpvNOW did not take it; "": nothing, or it is not there

private:
  bool connect(int &sock, void *&feed, size_t size);
  void run();
  bool listen(int sock); // takes in what came; false: the other end is gone
  void send(int sock, fpv::PciFeed &feed); // until the other end is gone
  bool tell(int sock, const Buffers &b);
  void beat(int sock); // the same, with plain pictures: only the fields' time, and what comes back
  const std::string _name, _socket;
  const Transmitter::Standard _standard;
  const bool _plain;
  int _to = -1;               // (under _filling) the socket, while fpvNOW is there
  Sound _sound{};             // (under _filling) sound()'s: the one being filled, so far with _sound_n
  size_t _sound_n = 0;
  double _sound_t = 0;        // ... when the last sample was
  Buffers _buffers{};         // (under _filling) ... and what they come in; set 0: nothing yet
  std::array<int, Buffers::kSlots> _fds{};
  std::atomic<double> _hz;
  std::array<std::atomic<float>, 2> _cn{40.f, 40.f};
  std::atomic<bool> _stop{false}, _connected{false}, _wide{false};
  std::atomic<uint64_t> _fields{0}, _late{0};
  const Air _air;
  std::mutex _filling;
  std::condition_variable _begun; // a field, with _m
  mutable std::mutex _m; // what follows
  struct Picture {
    std::vector<uint8_t> px;
    int width = 0, height = 0;
  } _fill, _next, _now; // (_fill: picture()'s, by _filling; _now: _thread's)
  bool _new = false;
  std::string _problem;
  struct Heard {
    double at; // (steady, s)
    Sticks s;
  };
  std::deque<Heard> _heard; // the sticks' packets, the last one and those of a quarter of a second before
  std::atomic<uint64_t> _packets{0};
  std::thread _thread; // (last: it uses the others)
};

} // namespace sim
