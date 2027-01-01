// SPDX-License-Identifier: GPL-2.0-only
// ExpressLRS by a receiver that hears 20 MHz of the band at a time (an AIC8800D80, 20 MS/s) and loses some samples whenever it is tuned. Every fourth of its
// samples is what ElrsSlots takes of a Realtek adapter: the band folded into 5 MHz, here a quarter of it. So it is tuned to 2442 MHz and steps of 5 from there only:
// then every channel lies where it always does. ElrsSlots finds the link, without a binding phrase, and reads it; this says where to tune for its next
// hops, and only where they lie outside of what is heard. No radio in here: samples in, packets and tunes out.
#pragma once
#include <complex>
#include <cstdint>
#include <vector>

#include "elrs_slots.h"

namespace fpv {

class ElrsHopper {
public:
  static constexpr double kFs = 20e6;
  static constexpr int kHome = 2442; // MHz: where it looks for a link: the sync channel is near the middle
  struct Tune {
    uint64_t by = 0; // from this sample on it has to hear there; 0: at once
    int mhz = 0;
  };
  ElrsHopper() { _scan.reset(kFoldFs, ElrsSlots::kCentre), _slots.reset(); }
  // A block of samples (signed 8 bits, I Q), taken at mhz; sample: its first one's number (more than the last block's end: some were lost). utc_end: just after its
  // last one. pk: the packets in them, as ElrsSlots::feed gives them; link: as there
  void feed(const int8_t *iq, size_t n, uint64_t sample, double utc_end, std::vector<studio::elrs::Packet> &pk, int link);
  // The next tune that is due within kAhead, each once
  bool tune(Tune &t);
  static constexpr double kAhead = 0.03; // s
  const ElrsSlots &slots() const { return _slots; }
  void yours(uint64_t uid) { _slots.yours(uid); } // (ElrsSlots::yours)
  bool unread() const { return _scan.unread(); }
  bool scans = true; // while a link is followed, two fifths of the time (for the others); else a moment every 10 s. Both: all of it when nothing of the link was read for kMissed
  bool all = false;  // ... and with `scans` all of the time: another radio that is switched on is in the list three times as soon
  static constexpr double kMissed = 0.1; // s
  bool late = false; // newer samples wait already: no search now while a link is followed (it is most of the work, and a tune told late costs more packets)

private:
  studio::elrs::Scanner _scan;
  ElrsSlots _slots;
  std::vector<std::complex<float>> _few;
  // While nothing of the link is heard (for 1 s; and in the 10 s after one was followed by turns with the fold) the Scanner gets the middle alone, 2440 to 2444 MHz, where both sync channels are, and not the fold: that lays the noise of
  // four times as much on them, and a sync packet is what a link is known by (of ExpressLRS 4 nothing else). MEASURED beside the running simulator: 16 dB over
  // the noise so, 10 in the fold, where the Scanner needs 9 without a break
  void middle(const int8_t *iq, size_t n, uint64_t first, size_t skip);
  std::vector<std::complex<float>> _mid;
  std::vector<int16_t> _re = std::vector<int16_t>(64), _im = _re; // the samples with the last block's end before them
  double _heard = -1, _followed = -1e9; // (s) the last packet of the link from the Scanner; when it was followed last
  int _which = -1;                      // the link that was followed last
  bool _calm = false;                   // the Scanner has the middle now
  uint64_t _next = ~0ull; // the sample due next, of every fourth
  double _t = 0;          // the last one's time: their number / 5 million
  int _mhz = kHome;       // the last tune's
  uint64_t _read = 0;     // packets of the link,
  double _last = 0;       // ... and the time of the last one (s)
  double _sure = 0;       // up to here (s) all hops lie within it
};

} // namespace fpv
