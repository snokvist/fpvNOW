// SPDX-License-Identifier: GPL-2.0-only
// One ExpressLRS 3 link followed by a receiver that hears 20 MHz of the band at a time (an AIC8800D80, 20 MS/s) and loses some samples whenever it is
// tuned. No binding phrase: on the sync channel it waits for a sync packet, which says all but 7 bits of what the hop order is made from; the next hops
// that it hears there say which of the 128 orders it is. Then elrs::Follower reads the packets, and the receiver is tuned only where the next hop lies
// outside of what it hears. No radio in here: samples in, packets and tunes out.
#pragma once
#include <array>
#include <complex>
#include <cstdint>
#include <deque>
#include <memory>
#include <vector>

#include "elrs_follow.h"

namespace fpv {

class ElrsHopper {
public:
  using cf = std::complex<float>;
  using Slot = studio::elrs::Follower::Slot;
  static constexpr double kFs = 20e6;
  static constexpr int kHome = 2441; // MHz: where it waits, the sync channel in the middle
  struct Tune {
    uint64_t by = 0; // from this sample on it has to hear there
    int mhz = 0;
  };
  ElrsHopper();
  ~ElrsHopper();
  // A block of samples, taken at mhz; sample: its first one's number (more than the last block's end: some were lost). slots: the link's, as they end
  void feed(const cf *x, size_t n, uint64_t sample, int mhz, std::vector<Slot> &slots);
  // The next tune that is due within kAhead, each once. by 0: at once
  bool tune(Tune &t);
  static constexpr double kAhead = 0.03; // s

  enum class State { Waits, Learns, Follows };
  State state() const { return _state; }
  studio::elrs::Follower::Status status() const;
  struct Counts {
    uint64_t syncs = 0, votes = 0, hops = 0, tunes = 0;
    double learned_s = 0; // from the sync packet until the order was known
  };
  Counts counts() const { return _n; }

private:
  struct At { // the channel from this sample on (5 MS/s, counted from _zero)
    uint64_t at;
    int channel;
  };
  void search();
  void learn(const studio::elrs::Packet &p);
  void follow(const studio::elrs::Packet &p, long slots, const studio::elrs::Uid &uid);
  void narrow(const cf *x, size_t n, int mhz);
  bool hears(int mhz, int channel) const;

  State _state = State::Waits;
  Counts _n;
  bool _began = false;
  uint64_t _next = 0, _base = 0; // the sample due next; the first one ever
  studio::elrs::Scanner _scan;
  std::vector<studio::elrs::Packet> _found;
  // Learns
  studio::elrs::Packet _sync;
  const studio::elrs::Mode *_mode = nullptr;
  long _voted = 0;
  int _votes = 0;
  std::vector<std::array<uint8_t, studio::elrs::kHopLength>> _orders;
  std::vector<int> _score;
  // Follows
  std::unique_ptr<studio::elrs::Follower> _follower;
  std::vector<studio::elrs::Follower::Hop> _hops;
  uint64_t _zero = 0, _made = 0; // the follower's first sample, as the chip counts; how many it has had
  std::deque<At> _plan;          // hops to come
  int _channel = 0, _mhz = kHome; // now; the last tune's
  size_t _looked = 0;             // of _plan: so many lie within _mhz
  std::vector<cf> _in, _out;      // not yet narrowed; narrowed
};

} // namespace fpv
