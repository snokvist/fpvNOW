// SPDX-License-Identifier: GPL-2.0-only
// One ExpressLRS link, 3.x or 4, followed through its hops by a receiver that hears one channel at a time. It waits on the sync
// channel for a sync packet of the binding phrase, which says where in the hop order the link is; from then on it says when
// to tune where, and reads the packet of every slot. No radio in here: samples in, hops out.
// Which version it is, its sync packet says: the two sync channels are 1 MHz apart, and both are heard from the one it waits on.
//
// Made for wsdr-pocket (the M5Stack Cardputer Zero's own Wi-Fi chip hears 5 MHz at a time); fpvNOW's adapters hear the whole band
// and need only its hop order (hop_sequence). Live there at 50, 100, 250, 333 and 500 Hz
// (30 s each with one radio, 2026-12-28); 150 Hz differs only in the numbers of its Mode: made packets only so far.
// ExpressLRS 4: from its source, and measured in elrs-pocket, which has this file as it is (its docs/measurements.md, 2026-12-30): a RadioMaster XR2 with the
// official transmitter build of 4.1.0 heard at all six rates, 137227 of 137238 packets in five minutes at 500 Hz; and sent to a real receiver at all six.
#pragma once

#include <array>
#include <complex>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "../third_party/wsdr-studio/elrs.h"

namespace studio::elrs {

constexpr int kChannels = 80, kSyncChannel = 41, kHopLength = 240; // channel k: 2400.4 + k MHz
constexpr int kSyncChannel4 = 40;                                  // ExpressLRS 4's
inline double channel_mhz(int k) { return 2400.4 + k; }
using Uid = std::array<uint8_t, 6>;
// The order in which the link with this UID uses the channels. ota: ExpressLRS 3 or 4
std::array<uint8_t, kHopLength> hop_sequence(const Uid &uid, int ota = 3);
// ExpressLRS 4's numbers of the rates, in a sync packet
inline int number4(int rate_hz) {
  switch (rate_hz) {
  case 50: return 21;
  case 100: return 23;
  case 150: return 24;
  case 250: return 27;
  case 333: return 28;
  case 500: return 29;
  default: return -1;
  }
}

class Follower {
public:
  struct Hop {
    uint64_t at;  // be on it from this sample on (counted from the first one fed); 0: now
    int channel;
  };
  struct Slot {        // one of the link's slots, as soon as its packet is read, or its time is over
    uint64_t at = 0;   // the sample where its packet begins, or should have
    int channel = 0;
    uint8_t nonce = 0; // the link's packet counter (where a sync packet says another than was known, that one: not ok, and a new lock)
    bool telemetry = false; // the transmitter listens in this one (ExpressLRS 4: or its receiver was heard in it)
    bool ok = false;   // read, and it is this link's; the rest only then
    // ExpressLRS 4: a packet came, but it may be its receiver's answer, which looks like a stick packet there: not ok, it does not count, and its sticks
    // are not to be used. Only where an answer cannot be told by its time (500 Hz), when a sync packet may have been missed: then in every second slot
    bool doubtful = false;
    int type = 0;      // kSticks ..
    uint8_t bytes[kBytes] = {0};
    uint8_t full[kFullBytes] = {0}; // as it was sent, at an 8-channel rate (100 and 333 Hz): it has more channels than bytes can say
    int sticks[4] = {0};    // 0..1023; a stick packet's
    int model = -1;    // as Status::model, with this packet
    int switches = 0;  // as Status::switches, with this packet (after a change of the radio's model a few packets may still be of the mode before)
    int fixed = 0;     // bits corrected
    float cfo_hz = 0, dbfs = 0; // carrier offset; the packet's power (0: a full-scale carrier)
  };
  struct Status {
    bool locked = false;
    int ota = 3;             // ExpressLRS 3 or 4: the link's, or the last one's
    int rate_hz = 0, tlm_ratio = 0; // 1 slot in tlm_ratio is telemetry; 0: none
    int quality = 0;         // % of the last 100 packets that were read
    uint64_t sent = 0, read = 0; // since it locked; telemetry slots do not count
    double clock_ppm = 0;    // the link's clock against the samples'
    unsigned locks = 0;      // times it found the link
    // The radio's Model Match, as the last sync packet had it: the number of the model that is to obey, 0 to 62; -1: it is off (or the model is
    // number 63: ExpressLRS sends the same then). A receiver of another number hears the link, and must not hand on its sticks: that is the caller's to see to
    int model = -1;
    int switches = 0;        // the last sync packet's switch mode: 0 "wide" (at 100 and 333 Hz 8 channels; in ExpressLRS 3 it may also be 12), 1 "hybrid" (16 channels),
                             // 2 (ExpressLRS 4 only) 12 channels
  };
  // fs: 5e6 (what Demod and Scanner take). off_hz: where a channel's centre is in the samples while tuned to it.
  // only: ExpressLRS 3 or 4, and a link of the other version is not taken; 0: whichever is there. It waits on waits_on(only) then
  Follower(const Uid &uid, double fs, double off_hz, int only = 0);
  ~Follower();
  Follower(const Follower &) = delete;
  Follower &operator=(const Follower &) = delete;
  static constexpr int waits_on(int only = 0) { return only == 4 ? kSyncChannel4 : kSyncChannel; }
  // Begin on waits_on(only). Contiguous samples, in order. The slots that ended in them are added to slots, and to hops where to be
  // next: in order, some 0.3 s ahead, never twice; a time already past means at once. After kLostS without a packet the link
  // is lost: one hop (at 0) back to it. And when a sync packet says another place than was known: one (at 0) to the channel it came on, and on from there as a
  // new lock. Hops given before such a one and not yet done are then void.
  void feed(const std::complex<float> *x, size_t n, std::vector<Slot> &slots, std::vector<Hop> &hops);
  Status status() const;

  static constexpr double kLostS = 2; // seconds without a packet
  static constexpr int kMaxAhead = 24; // hops given and not yet due, at most (the CYW43439's queue has 32)

private:
  struct Impl;
  std::unique_ptr<Impl> _d;
};

} // namespace studio::elrs
