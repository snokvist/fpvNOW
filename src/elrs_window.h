// SPDX-License-Identifier: GPL-2.0-only
// A receiver that hears a part of the 2.4 GHz band, moved along with one ExpressLRS link: which way it hops, and so where to tune when. No radio
// in here: the packets elrs::Scanner finds go in, the moves come out. It needs no binding phrase: a sync packet (each some seconds, on a channel
// heard while it waits) says where in the hop order the link is and all but 7 bits of what the order is made from, and the channels of the
// next packets tell which of the 128 orders it is.
#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "elrs_follow.h"

namespace fpv {

class ElrsWindow {
public:
  // One of the synthesizer's steps: 2407 + 5 * step MHz
  static constexpr int kFirst = 1, kLast = 13;
  static constexpr int home(double fs) { return fs < 8e6 ? 7 : 6; } // (the sync channel, 2441.4 MHz, is well beside the carrier; in 5 MHz only just)
  static double step_mhz(int step) { return 2407 + 5 * step; }
  struct Move {
    double t; // on the packets' clock (Packet::t)
    int step;
  };
  // fs: the samples' rate, so how much is heard
  void reset(double fs, int step);
  // The packets found, in samples up to `now`. link: the one to follow (Packet::seed), -1: the one heard most
  void packets(const std::vector<studio::elrs::Packet> &pk, int link, double now);
  // Where to be next, up to kAhead from `now` on: in order, never twice. One at `now`: at once
  void plan(double now, std::vector<Move> &out);
  bool follows() const { return _state == State::Follows; }
  int link() const { return _link; }
  unsigned moves() const { return _moves; }
  static constexpr double kAhead = 0.09;
  static constexpr double kLost = 1.5; // s without a packet: back home

private:
  enum class State { Waits, Learns, Follows } _state = State::Waits;
  double _reach = 17, _beside = 1;
  int _link = -1, _home = 6, _step = 6;
  bool _homing = false;
  unsigned _moves = 0;
  const studio::elrs::Mode *_m = nullptr;
  // Slot n begins at _t + n * _period; its packet counter is _nonce + n, and at n = 0 the link is at _index in the hop order
  double _t = 0, _period = 0, _heard = 0;
  int _nonce = 0, _index = 0;
  int _wrong = 0;
  long _planned = 0; // the last hop looked at
  using Order = std::array<uint8_t, studio::elrs::kHopLength>;
  std::vector<Order> _orders; // (which one: _which)
  std::vector<int> _score;
  int _seen = 0;
  size_t _which = 0;
  studio::elrs::Uid _uid{};
  std::array<int, 1 << 14> _count{}; // of each link's packets, fading (to follow the one heard most)

  bool hears(int step, double mhz) const;
  long hop_of(long n) const { return (_nonce + n) / _m->hop_every - _nonce / _m->hop_every; }
  int channel(const Order &o, long hop) const { return o[static_cast<size_t>((_index + hop) % studio::elrs::kHopLength)]; }
  void sync(const studio::elrs::Packet &p);
  void leave(double now);
};

} // namespace fpv
