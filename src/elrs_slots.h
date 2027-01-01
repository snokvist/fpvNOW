// SPDX-License-Identifier: GPL-2.0-only
// One ExpressLRS link, 3 or 4, read slot by slot from the whole 2.4 GHz band, folded into 5 MHz (a Realtek adapter: Adapter::listen_elrs) or as it is
// (a MediaTek card: 80 MS/s of one antenna, or 20 of both, the band folded four times; the link's channel alone is brought to 5 MS/s, for each packet, and the
// Scanner has a part of the samples): once it is known
// when it sends and on which channel, each packet is read where it has to be. elrs::Scanner finds the link and shows the others.
// It needs no binding phrase: a sync packet (each some seconds) says where in the hop order the link is and all but 7 bits of what the
// order is made from, and the packets of the next hops tell which of the 128 orders it is. One of ExpressLRS 4 leaves 15 bits open: 32768 orders, which
// are made over half a second and fall away with each hop heard; it takes about 13 hops, not 9 (of an AIC8800D80's 20 MHz: 60, not 40).
// In 4 a receiver's answer looks like a packet with sticks: only a packet with an odd counter comes out as sticks, the others as kData (or kTelemetry, in the
// slots the last sync packet gave the receiver). The packets are elrs_follow.h's; no link of 4 has been heard by this yet, only made ones.
//
// The fold: channels 5 MHz apart lie on each other. Only one of them is the link's at a time, but the noise and the Wi-Fi of
// the whole band lie under it. Against that: no detector and no sync word to be found; each symbol from both antennas, weighed by what is under
// it (one strong emitter's direction taken out); the code read from the symbols' energies, not from the likeliest ones; the CRC with the
// link's own seed decides. (The idea and its first program: a review of 2026-12-29. MEASURED: docs/measurements.md)
#pragma once

#include <array>
#include <complex>
#include <cstdint>
#include <memory>
#include <vector>

#include "elrs_follow.h"

namespace fpv {

constexpr double kFoldHz = 2442e6, kFoldFs = 5e6; // the tuner's centre, 80 MHz wide; the samples a second

class ElrsSlots {
public:
  using cf = std::complex<float>;
  ElrsSlots();
  ~ElrsSlots();
  ElrsSlots(const ElrsSlots &) = delete;
  ElrsSlots &operator=(const ElrsSlots &) = delete;
  // Where a channel is in the samples (Hz). They are to be shifted by -0.5 MHz first: then none lies over the edge of the 5 MHz
  static double offset(int channel) { return (channel % 5 - 2.1) * 1e6; }
  static constexpr double kShift = -0.5e6, kCentre = kFoldHz - kShift; // (for Scanner::reset)

  // The samples begin anew (a retune): folded into 5 MS/s, or 80 or 20 MS/s around centre_hz. A link that was followed is found again by its clock, from the
  // packets the Scanner sees of it: one of ExpressLRS 3 without a sync packet, one of 4 from its next one on (the Scanner does not name its packets before).
  // Until a sync packet has come its packets have no counter (Packet::nonce): the clock of the new samples is the computer's
  void reset(double fs = kFoldFs, double centre_hz = kCentre);
  // Contiguous samples of both antennas, shifted; t_end, utc_end: just after the last one. pk: what the Scanner found in them; comes
  // back with this link's packets, each once. link: the one to follow (Packet::seed), -1: the one heard most. b: null with one antenna
  void feed(const cf *a, const cf *b, size_t n, double t_end, double utc_end, std::vector<studio::elrs::Packet> &pk, int link);
  // ... at 80 or 20 MS/s: the bank's words (wsdr::la_i, la_q; both: la_i_b, la_q_b too), of which hardly half are ever unpacked
  void feed(const uint64_t *words, bool both, size_t n, double t_end, double utc_end, std::vector<studio::elrs::Packet> &pk, int link);
  // The Scanner's samples a second then: of one antenna 20 million (every fourth), of two 10 (every second)
  static constexpr double scan_fs(double fs) { return fs == 80e6 ? 20e6 : 10e6; }
  // Samples were lost before the next feed: how many. about: only to some 10 us (an AIC8800D80, at each tune)
  void gap(uint64_t lost, bool about = false);
  // The UID of the user's binding phrase, if one is typed in: its six bytes, the first on top; 0: none. That link's hop order is known with it: it is
  // followed from its first sync packet on, with no hops to be heard first (a second and more with ExpressLRS 4 or an AIC8800D80: elrs_hopper_test)
  void yours(uint64_t uid);
  int follows() const; // the link; -1: none yet
  // Where a link that is followed is next, for a receiver that does not hear the whole band (elrs_hopper.h): the hop after the one of the last packet read, or
  // `later` ones after that. t: when its first packet begins, on the clock of feed's t_end; quiet: s without a packet before it
  struct Hop {
    double t, quiet;
    int channel;
  };
  Hop hop(int later) const;

  struct Counts {
    uint64_t slots = 0, read = 0; // of the link's packets that were due (its telemetry's slots left out)
    uint64_t again = 0;           // read at the second try, a strong emitter's direction left out
    uint64_t asked = 0, answers = 0; // slots for its receiver's answers, and those read
  };
  Counts counts() const;

private:
  struct Impl;
  std::unique_ptr<Impl> _d;
};

} // namespace fpv
