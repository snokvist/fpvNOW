// SPDX-License-Identifier: GPL-2.0-only
#include "elrs_channels.h"

#include <algorithm>
#include <cstdlib>

#include "../third_party/wsdr-studio/elrs.h"

namespace fpv {
namespace {

using namespace rc;
using namespace studio::elrs;

// 0 .. most, evenly over low to high
uint16_t from_n(int v, int most) { return static_cast<uint16_t>(v * (kHigh - kLow) / most + kLow); }
// The 3 bits of AUX2 to AUX7: six places, and 7 for the middle
uint16_t from_3(int v) { return v == 0 ? kLow : v == 5 ? kHigh : v > 5 ? kMid : static_cast<uint16_t>(v * 240 + 391); }
constexpr unsigned kAll = 0x7f; // AUX2 to AUX8

} // namespace

uint16_t stick_channel(int v) { return static_cast<uint16_t>((v * (kMax - kMin) * 2 / 1023 + kMin * 2 + 1) / 2); }

bool Unpacker::packet(const uint8_t *b, int nonce, int ratio, uint16_t seed, Channels &out, bool hybrid) {
  const bool turns = (b[6] >> 7) != (_ch[4] == kHigh);
  if (turns && !_turning) {
    std::copy_n(b, kBytes, _held.begin()), _held_nonce = nonce, _turning = true;
    return false;
  }
  if (turns) // (it was true: its switch counts too)
    take(_held.data(), _held_nonce, ratio, seed, out, hybrid);
  _turning = false;
  return take(b, nonce, ratio, seed, out, hybrid);
}

bool Unpacker::take(const uint8_t *b, int nonce, int ratio, uint16_t seed, Channels &out, bool hybrid) {
  // Only with "wide" switches does a stick packet's CRC take in its place in the hop: its seed is not the link's then (ExpressLRS 3)
  const bool wide = ota == 4 ? !hybrid : seed_of(b) != seed;
  int s[4];
  sticks_of(b, s);
  for (size_t i = 0; i < 4; i++)
    _ch[i] = stick_channel(s[i]);
  _ch[4] = b[6] & 0x80 ? kHigh : kLow;
  if (ota == 4)
    _ch[13] = _ch[4];
  if (wide && nonce < 0) {
    // (one of the switches, or the power: not known which)
  } else if (wide) {
    const unsigned n = static_cast<unsigned>(nonce), k = ((n & 7u) + (n >> 3 & 1u)) % 8; // which switch, by the packet counter; 7: the transmitter's power
    if (k < 7) {
      const bool six = ota == 4 || (ratio > 1 && ratio < 8); // (the seventh bit is telemetry's)
      _ch[5 + k] = six ? from_n(b[6] & 63, 63) : from_n(b[6] & 127, 127), _known |= 1u << k;
    }
  } else if (const unsigned k = b[6] >> 3 & 7; k >= 6) {
    _ch[11] = from_n(b[6] & 15, 15), _known |= 1u << 6;
  } else {
    _ch[5 + k] = from_3(b[6] & 7), _known |= 1u << k;
  }
  out = _ch;
  return _known == kAll;
}

// So many packets of the first set in a row: there is no second one. (A weak link loses many. With 16 channels the next of the second set ends it)
constexpr unsigned kRow = 24, kRow16 = 12;
constexpr unsigned kFirst = 8, kBoth = 4; // so many packets before the first is handed on: only one set seen, or both

void Unpacker::sync(bool sixteen) {
  _told = sixteen != _sixteen ? _told + 1 : 0;
  if (!_sixteen && _row >= kRow) // it had 12 channels, and has 8 now
    _known &= ~(2u << 8), std::copy_n(at_rest().begin() + 9, 4, _ch.begin() + 9);
  if (_doubt)
    _row = 0;
  _doubt = _both = false;
}

bool Unpacker::full(const uint8_t *b, bool sixteen, Channels &out) {
  // Two times four channels of 10 bits, the whole of CRSF's 11 without the last bit; byte 0: 0x40 the second set, 0x80 AUX1; in ExpressLRS 4 "armed",
  // and AUX1 is the first of the other four
  if (ota == 4 && (sixteen || b[0] & 0x40))
    return false;
  if (sixteen != _sixteen) {
    if (_known && _told < 2) // (as ExpressLRS's receivers: another model's sync packets come before its sticks do)
      return false;
    forget(), _sixteen = sixteen;
  }
  // Does it say something else of AUX1? In ExpressLRS 4 that has 10 bits, and nobody knows from where on the flight controller arms: an eighth of the way is far
  const auto aux1 = [](const uint8_t *p) {
    int t[4];
    return sticks_of(p + 5, t), t[0] << 1;
  };
  const auto differs = [&](const uint8_t *p, bool armed, int at) { return (p[0] >> 7) != armed || (ota == 4 && std::abs(aux1(p) - at) > (kHigh - kLow) / 8); };
  if (differs(b, _ch[ota == 4 ? 13 : 4] == kHigh, _ch[4])) {
    if (!_turning || differs(b, _held[0] >> 7, aux1(_held.data()))) {
      std::copy_n(b, kFullBytes, _held.begin()), _turning = true;
      return false;
    }
    take_full(_held.data(), out); // (it was true)
  }
  _turning = false;
  return take_full(b, out);
}

bool Unpacker::take_full(const uint8_t *b, Channels &out) {
  const bool sixteen = _sixteen, second = b[0] & 0x40, high1 = b[0] & 0x80;
  const size_t low = sixteen && second ? 8 : 0, high = sixteen ? low + 4 : (second ? 9 : 5) - (ota == 4);
  int s[4], t[4];
  sticks_of(b, s), sticks_of(b + 5, t); // (bytes 1 to 5, and 6 to 10)
  // Has the radio been set to another number of channels? Read the old way, AUX2 would be AUX1, or channels 9 to 12 the sticks. With 16 AUX1 is there
  // twice, and must be the same; and the sets take turns, or there is but one.
  if (sixteen ? !second && (high1 ? t[0] < 496 : t[0] > 496) : second && !_both && _row >= kRow)
    _doubt = true;
  const bool alone = sixteen && !second && _row >= kRow16;
  _row = second ? 0 : _row + 1, _both |= second;
  if (_doubt || alone)
    return false;
  for (size_t i = 0; i < 4; i++)
    _ch[low + i] = static_cast<uint16_t>(s[i] << 1), _ch[high + i] = static_cast<uint16_t>(t[i] << 1);
  _ch[ota == 4 ? 13 : 4] = high1 ? kHigh : kLow; // (with 16 channels its 10 bits are there too, but in one set only, and they could be AUX2's of 8 channels)
  _known |= second ? 2u << 8 : 1u << 8;
  _heard++;
  out = _ch;
  if (!sixteen && _known >> 8 != 3)
    out[12] = kMid; // (8 channels: there is none)
  // That there are only 8 no packet says: some are waited for, in case that there are 12 and the other set was lost. And with both sets known a few
  // as well: another model's sync packets can come before the last one's sticks have ended
  return _known >> 8 == 3 ? _heard >= kBoth : !sixteen && _heard >= kFirst;
}

} // namespace fpv
