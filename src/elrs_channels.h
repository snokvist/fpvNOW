// SPDX-License-Identifier: GPL-2.0-only
// A stick packet's channels, all that ExpressLRS 3 and 4 send: which one is where in the packet. (From elrs-pocket, src/radio/packet.h, where it is tried against
// what ExpressLRS's own code sends, and 4 against a real radio of 4.1.0; the packet's own coding is wsdr-studio's elrs.h)
#pragma once
#include <array>
#include <cstdint>

namespace fpv {

using Channels = std::array<uint16_t, 16>; // CRSF's: 172 .. 1811 for a stick's whole way, the middle 992; roll, pitch, throttle, yaw, AUX1 (arm), ..

namespace rc {
constexpr uint16_t kMin = 172, kLow = 191, kMid = 992, kHigh = 1792, kMax = 1811;
}
inline Channels at_rest() { // sticks in the middle, throttle at the bottom, all switches low: disarmed
  Channels c;
  c.fill(rc::kLow), c[0] = c[1] = c[3] = rc::kMid, c[2] = rc::kMin;
  return c;
}
uint16_t stick_channel(int v); // of a packet's 0 .. 1023

// Four sticks and AUX1 are in every packet, AUX2 to AUX8 come in turns.
class Unpacker {
public:
  int ota = 3; // the link's version, 3 or 4. In 4 channel 5 is "armed", as a radio with no other arm switch sends it, and so is channel 14, where its receivers put it
  // nonce: the link's packet counter (it says which of the "wide" switches is in it; -1: not known, that one is left out); ratio: 1 packet in so many is telemetry (0: none); seed: the link's.
  // True: every channel is known, and out holds them. Until each switch has been heard once it says false: a switch must not be guessed.
  // One packet alone neither arms nor disarms (as in elrs-pocket): a damaged one can pass its CRC of 14 bits by chance, and none of it is true then. The first
  // that says something else of channel 5 than what is known is held, all of it, and it says false; the next one with sticks says whether it counts.
  // hybrid: ExpressLRS 4's switch mode, which only its sync packet says (3's shows in the packet)
  bool packet(const uint8_t *b, int nonce, int ratio, uint16_t seed, Channels &out, bool hybrid = false);
  // The same for one of 13 bytes. sixteen: the link sends 16 channels in turns ("hybrid" in its sync packets), not 8 or 12. Only a sync packet
  // says which it is, and a radio can be set to another while it sends: what does not look like the last one's is not handed on before the next one.
  // ExpressLRS 4: only a link with 8 channels, and AUX1 has all its steps; with 12 or 16 the sticks or AUX1 are in every other packet only, and it says false.
  // One alone neither arms nor disarms here either: in 4 that is "armed", and AUX1 when it has moved far
  bool full(const uint8_t *b, bool sixteen, Channels &out);
  void sync(bool sixteen); // a sync packet has come, and says this: call it before full()'s next
  void forget() { _known = _heard = _row = _told = 0, _both = _doubt = _turning = false, _ch = at_rest(); } // the link is lost, or has another rate. (That can be one that does not send them all)

private:
  bool take(const uint8_t *b, int nonce, int ratio, uint16_t seed, Channels &out, bool hybrid);
  bool take_full(const uint8_t *b, Channels &out);
  Channels _ch = at_rest();
  std::array<uint8_t, 13> _held{}; // if _turning: the packet, of 8 bytes or of 13
  int _held_nonce = 0;
  bool _turning = false;
  unsigned _known = 0, _heard = 0, _row = 0;            // _heard, _row: full()'s packets; those of the first set in a row
  unsigned _told = 0;                                   // sync packets in a row that say another number of channels
  bool _sixteen = false, _both = false, _doubt = false; // _both: the second set has come since the last sync packet
};

} // namespace fpv
