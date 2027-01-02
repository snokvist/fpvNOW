// SPDX-License-Identifier: GPL-2.0-only
// ExpressLRS 2.4 GHz: the links one adapter hears (wsdr-studio's elrs::Scanner finds their packets), each with its
// sticks and what its receiver sends back: its link statistics, and the flight controller's battery and flight mode
// (CRSF frames in chunks). The part of wsdr-studio's web/src/look/elrs.ts that one stream needs.
#pragma once
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "../third_party/wsdr-studio/elrs.h"
#include "elrs_channels.h"

namespace fpv {

constexpr double kElrsHz = 2440e6; // the band's centre: 2400.4 .. 2479.4 MHz, all of it at 80 MS/s, half at 40

struct RcChannels { // a radio's, as they came: from a receiver on a serial port, as that says it, or over the air (ElrsLinks::channels_to)
  bool heard = false; // its transmitter; without: the channels are the last ones, or none
  Channels ch{};
  int dbm = 0, lq = 0; // the receiver's (over the air: its quad's, when that answers)
};

// A link as of now
struct ElrsLink {
  uint16_t id = 0; // the seed its packets' CRC is right with: its binding phrase's (wsdr-studio's link id)
  int rate = 0;    // packets a second
  int seen = 0;    // %: its packets decoded in the last 2 s, of those it sent
  int ratio = 0;   // it leaves one packet in so many out, for its receiver to answer in (0: none, or not known)
  float db = NAN;  // its transmitter's packets over the channels' noise, the last second's mean
  bool lost = false;
  int sticks[4] = {-1, -1, -1, -1}; // channels 1-4 (roll, pitch, throttle, yaw), 0..1023; -1: none yet
  int arm = -1;                     // channel 5: 1 armed, 0 not, -1 not seen yet
  // ... to steer by: each stick's middle one of the last three packets, channel 5 where those agree (else -1), and when
  // the last came in (now_s; from a receiver on a serial port: boot_s)
  int steady[4] = {-1, -1, -1, -1}, steady_arm = -1;
  double sticks_at = 0;
  // its receiver's (telemetry), the last of each
  bool heard = false; // the transmitter as the receiver hears it:
  int dbm = 0, lq = 0;
  float snr = 0;
  bool battery = false;
  float volts = 0, most_volts = 0; // (the most it has said)
  int percent = 0;
  bool gauged = false; // the flight controller knows the percentage (it has said more than 0 once): 0 is empty
  bool metered = false; // the flight controller measures the current (it has said more than 0 once):
  float amps = 0;
  int mah = 0; // used
  std::string mode; // the flight controller's flight mode ("" none yet; not read in ExpressLRS 4)
  double mode_at = 0; // when it last came (now_s)
  bool mode_old = false; // ... the receiver has not answered for a while since: not to be shown (stick_nav.h goes by it all the same)
};

// ... from its last three stick packets
struct Steady {
  std::deque<std::array<int, 5>> three; // the sticks, channel 5
  void add(ElrsLink &l);                // (its sticks and arm are new)
};

uint8_t crsf_crc(const uint8_t *b, size_t n); // CRSF's checksum: CRC-8, polynomial 0xD5

class ElrsLinks {
public:
  // (the adapter's thread) the packets in samples scanned up to t_utc; channels: of the 80, those in its span
  void add(const std::vector<studio::elrs::Packet> &pk, double t_utc, int channels, bool unread = false);
  void clear();
  std::vector<ElrsLink> list(); // in the order found; one gone a minute is left out
  bool unread() const;          // there is one at a rate that is not read (Scanner::unread)
  int channels() const;         // (0: nothing scanned yet)
  // The link its adapter is to go along with over the whole band, if it can (Settings::elrs_link; -1: the one heard most), and the one it does
  // go along with (-1: none, it stays where it is)
  std::atomic<int> wanted{-1}, followed{-1};
  std::atomic<uint64_t> yours{0}; // the binding phrase's UID, for the adapter (ElrsSlots::yours); 0: none typed. Like the phrase it is in no file and no log
  std::atomic<bool> looked_at{false}; // the list is on the screen: the adapter is to hear the others as well as it can
  static constexpr int kNobody = -2; // wanted: as -1, but nobody's channels go to channels_to (a binding phrase is there, and its link was not heard yet)
  int flown() const; // the one whose channels go to channels_to now; -1: nobody's
  // Each stick packet's channels as it is read, on the adapter's thread: of `wanted`, or without one of the one `followed` last; never of another link that is
  // heard, or two radios would fly by turns. Not before all of its channels are known, and channel 5 turns only with the second packet that says so
  // (Unpacker; ElrsLink::arm is what each packet says, steady_arm what three agree on). In ExpressLRS 4 from every other packet: those its receiver
  // cannot have sent (ElrsSlots); at 100 and 333 Hz of a link with 8 channels only. Set before an adapter listens
  std::function<void(const RcChannels &)> channels_to;
  std::function<void(const std::vector<studio::elrs::Packet> &)> tap; // (for a test: each batch of packets, on the adapter's thread)

private:
  struct Recent {
    double t;
    int type;
    float db;
  };
  struct State {
    ElrsLink out;
    double last = 0;
    double answered = -1e9; // its receiver, last
    bool named = false; // a sync packet has come: it is the link's own ID
    std::deque<Recent> recent; // the last 2 s
    Steady steady;
    // the telemetry being read: the CRSF frame's chunks so far, the index due next, the last data packet, the last gaps
    int other = 0; // packets in a row at another rate
    Unpacker unpacker;
    bool told = false;    // a sync packet has come at this rate, and said:
    int ratio = 0;        // as its last sync packet had them: 1 packet in so many is telemetry's (0: none),
    bool sixteen = false; // "hybrid" switches (at an 8-channel rate: 16 channels; in ExpressLRS 4 there 12 too, where the sync packet says them)
    bool four = false;    // it has named itself as one of ExpressLRS 4
    int halves = 0;       // ExpressLRS 4 at an 8-channel rate: second sets of channels that are surely the radio's, each within a second of the one before,
    double half = -1e9;   // ... when the last one came,
    bool twelve = false;  // ... and as there were three, it counts as one of 12 channels: up to the first sync packet
    double more = -1e9;   // ... from here on
    std::vector<uint8_t> frame;
    size_t last_n = 0; // its last chunk's bytes
    int want = 1;
    double at = -1e9;
    std::deque<double> gaps;
  };
  void telemetry(State &l, const studio::elrs::Packet &p);
  static void forget_answers(State &l);
  static bool channels_of(State &l, const studio::elrs::Packet &p, Channels &ch); // false: it has none, or not all are known yet
  mutable std::mutex _m;
  std::map<uint16_t, State> _links;
  std::vector<uint16_t> _order;
  int _flown = -1; // the link whose channels go on when none is wanted: followed last. (The slot reader can lose it for a moment, and the Scanner still hears it)
  double _scanned = 0, _fed_at = 0;
  int _channels = 0;
  bool _unread = false;
};

} // namespace fpv
