// SPDX-License-Identifier: GPL-2.0-only
// The simulator's end: a Transmitter on a thread of its own, in real time, into the fpvNOW that listens (protocol.h); it is
// looked for until it is there, and again when it went. For a game: make one, then picture() for each frame and signal() as the
// quad flies, from any thread.
#pragma once
#include <array>
#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "protocol.h"
#include "transmitter.h"

namespace sim {

class Link {
public:
  Link(std::string name, Transmitter::Standard s, double hz, std::string socket = kSocket); // hz: the transmitter's channel, 5806e6
  ~Link();
  void picture(const uint8_t *rgba, int width, int height); // copied; goes out from the next field on
  void signal(float cn_a_db, float cn_b_db) { _cn[0] = cn_a_db, _cn[1] = cn_b_db; } // at the receiver's two antennas (Transmitter::make)
  void channel(double hz) { _hz = hz; }
  bool connected() const { return _connected; }
  uint64_t fields() const { return _fields; } // begun so far: a game that draws one picture for each has none for nothing
  uint64_t late() const { return _late; }     // how often it fell behind real time and left out what it had missed
  std::string problem() const;                // why fpvNOW did not take it; "": nothing, or it is not there

private:
  bool connect(int &sock, fpv::PciFeed *&feed);
  void run();
  void send(int sock, fpv::PciFeed &feed); // until the other end is gone
  const std::string _name, _socket;
  const Transmitter::Standard _standard;
  std::atomic<double> _hz;
  std::array<std::atomic<float>, 2> _cn{40.f, 40.f};
  std::atomic<bool> _stop{false}, _connected{false};
  std::atomic<uint64_t> _fields{0}, _late{0};
  mutable std::mutex _m; // what follows
  struct Picture {
    std::vector<uint8_t> px;
    int width = 0, height = 0;
  } _next, _now; // (_now: _thread's)
  bool _new = false;
  std::string _problem;
  std::thread _thread; // (last: it uses the others)
};

} // namespace sim
