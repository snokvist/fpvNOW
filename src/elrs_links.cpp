// SPDX-License-Identifier: GPL-2.0-only
#include "elrs_links.h"

#include <algorithm>
#include <utility>

#include "decode.h" // now_s
#include "elrs_follow.h" // number4

// (wsdr-studio's dsp.cpp has it; the ExpressLRS decoder is the only one of its parts here)
namespace studio {
std::mutex &fftw_plan_mutex() {
  static std::mutex m;
  return m;
}
} // namespace studio

namespace fpv {

namespace {

constexpr double kLost = 2, kLostFew = 7, kGone = 60; // s without a packet: lost (under 10 channels heard: later), gone
constexpr double kSilent = 15;                       // s without an answer of its receiver (at the slowest it has its turn every 2.6 s): what it said is old
constexpr double kMore = 11;                         // s: ExpressLRS sends a sync packet every 5

// A CRSF frame put together from its chunks: address, length (of what follows), type, payload, checksum; whole
// numbers big-endian. One that would not need all the chunks that came (spare: the bytes it may leave over), or whose checksum is wrong, was put together from two frames (a chunk was missed): left out. Read: the battery (0x08) and the flight mode (0x21).
void crsf(const std::vector<uint8_t> &f, size_t spare, ElrsLink &into) {
  if (f.size() < 2)
    return;
  const size_t len = f[1], end = len + 2;
  if (!(len >= 2 && end <= f.size() && end + spare > f.size()) || crsf_crc(f.data() + 2, end - 3) != f[end - 1])
    return;
  const uint8_t type = f[2];
  const uint8_t *d = f.data() + 3;
  const size_t n = end - 4;
  if (type == 0x08 && n >= 8) {
    into.battery = true;
    into.volts = static_cast<float>((d[0] << 8) | d[1]) / 10.f;
    into.most_volts = std::max(into.most_volts, into.volts);
    into.percent = d[7];
    into.gauged |= into.percent > 0;
    into.amps = static_cast<float>(std::max<int>(static_cast<int16_t>((d[2] << 8) | d[3]), 0)) / 10.f; // (signed, as what is used: a sensor a little off says less than 0)
    into.mah = d[4] & 0x80 ? 0 : (d[4] << 16) | (d[5] << 8) | d[6];
    into.metered |= into.amps > 0 || into.mah > 0;
  } else if (type == 0x21) {
    std::string m;
    for (size_t i = 0; i < n && d[i]; i++)
      if (d[i] >= 32 && d[i] < 127)
        m += static_cast<char>(d[i]);
    into.mode = m, into.mode_at = now_s(), into.mode_old = false;
  }
}

} // namespace

uint8_t crsf_crc(const uint8_t *b, size_t n) {
  uint8_t c = 0;
  for (size_t i = 0; i < n; i++) {
    c ^= b[i];
    for (int k = 0; k < 8; k++)
      c = c & 0x80 ? static_cast<uint8_t>((c << 1) ^ 0xd5) : static_cast<uint8_t>(c << 1);
  }
  return c;
}

void Steady::add(ElrsLink &l) {
  three.push_back({l.sticks[0], l.sticks[1], l.sticks[2], l.sticks[3], l.arm});
  if (three.size() > 3)
    three.pop_front();
  if (three.size() < 3)
    return;
  const auto &a = three[0], &b = three[1], &c = three[2];
  for (size_t i = 0; i < 4; i++)
    l.steady[i] = std::max(std::min(a[i], b[i]), std::min(std::max(a[i], b[i]), c[i]));
  l.steady_arm = a[4] == b[4] && b[4] == c[4] ? c[4] : -1;
}

// A telemetry packet's 6 bytes (bytes 1..6): a header (bits 1..0: 1 link statistics, 2 data; the rest: a data chunk's
// index), then 5. Link statistics: -dBm in 7 bits, the same of antenna 2 and the model match, link quality in 7 bits,
// SNR x 4 (signed). Data: a CRSF frame in chunks of 5 bytes, numbered 1, 2, ... with the last one 0; the receiver sends
// a chunk again until it is confirmed. Packets are missed, so a chunk is the next of its frame only when it comes no
// later than one missed data packet could explain, and the same index again is the same chunk only with the same bytes.
void ElrsLinks::telemetry(State &l, const studio::elrs::Packet &p) {
  const uint8_t *b = p.bytes + 1, *chunk = b + 1;
  size_t n = 5;
  // (ExpressLRS 4 says the kind in byte 0: 0 link statistics, laid out the same, 1 data, whose frames are not put together here)
  int kind = p.ota == 4 ? (studio::elrs::packet_type(p.bytes) == 0 ? 1 : 0) : b[0] & 3, k = b[0] >> 2;
  if (kind == 1) {
    l.out.heard = true;
    l.out.dbm = -(b[1] & 127);
    l.out.lq = b[3] & 127;
    l.out.snr = static_cast<float>(static_cast<int8_t>(b[4])) / 4.f;
  }
  if (studio::elrs::mode_for(p.rate_hz)->bytes == studio::elrs::kFullBytes) // (13 bytes: every one a chunk, of 10 bytes or of 6 after the link statistics)
    kind = 2, k = p.full[0] >> 3, chunk = p.full + (p.full[0] & 4 ? 5 : 1), n = p.full[0] & 4 ? 6 : 10;
  if (kind != 2)
    return;
  const double gap = p.t_utc - l.at;
  l.at = p.t_utc;
  if (gap > 1.5 / p.rate_hz && gap < 1e8) { // (under 2 packets apart: not two turns)
    l.gaps.push_back(gap);
    if (l.gaps.size() > 6)
      l.gaps.pop_front();
  }
  const bool late = !l.gaps.empty() && gap > 2.5 * *std::min_element(l.gaps.begin(), l.gaps.end());
  if (!late && l.want > 1 && (k == l.want - 1 || (k == 0 && n > l.last_n)) && std::equal(chunk, chunk + std::min(n, l.last_n), l.frame.end() - static_cast<long>(l.last_n)))
    l.frame.resize(l.frame.size() - l.last_n), l.want--; // the same chunk again, perhaps of another size: the receiver goes on from the last it sent
  if (late || (k == 0 ? l.want == 1 : k != l.want)) { // not the next of this frame: a new one's first, or nothing to go on with
    l.frame.clear();
    l.want = 1;
    if (k != 1)
      return;
  }
  l.frame.insert(l.frame.end(), chunk, chunk + n);
  l.last_n = n, l.want++;
  if (k == 0) {
    crsf(l.frame, l.want == 3 ? l.frame.size() : n, l.out); // (the last chunk's; one of a single chunk has an empty one after it)
    l.frame.clear();
    l.want = 1;
  }
}

// Its receiver is silent (the quad's battery is out, it is too far to be heard here, or its telemetry is off while armed): no figure of it stays as if it
// were of now. But the flight mode, by which the sticks are kept off the menu
void ElrsLinks::forget_answers(State &l) {
  l.out.heard = l.out.battery = l.out.gauged = l.out.metered = false, l.out.most_volts = 0, l.out.mode_old = true;
}

bool ElrsLinks::channels_of(State &l, const studio::elrs::Packet &p, Channels &ch) {
  using namespace studio::elrs;
  // ExpressLRS 4 (the layout as elrs-pocket has it, src/radio/packet.cpp, where it is measured against a real radio): a sync packet has the rate's number in
  // byte 3 and this one after it; only it says the switch mode. Sticks are what p.type says: never a packet that could be the receiver's answer (Scanner, ElrsSlots)
  const bool four = p.ota == 4;
  l.unpacker.ota = four ? 4 : 3;
  if (p.type == kSync) {
    const int how = p.bytes[four ? 4 : 3], code = how >> 1 & 7, mode = (how & 1) | (four ? how >> 7 << 1 : 0);
    if (four && (mode == 3 || p.bytes[3] != number4(p.rate_hz))) // (about to go to another rate: it says that one's)
      return false;
    if (four && l.sixteen != (mode != 0)) // (what is known of the switches was read the other way)
      l.unpacker.forget();
    if (p.t_utc >= l.more)
      l.twelve = false;
    l.told = true, l.ratio = code ? 256 >> code : 0, l.sixteen = mode != 0;
    l.unpacker.sync(l.sixteen);
    return false;
  }
  if (mode_for(p.rate_hz)->bytes == kFullBytes) { // (its second set of channels is kData in p.type)
    // ExpressLRS 4.0 and 4.1 have no word for 12 channels in the sync packet (its top bit is one only later): a second set shows them. With an odd counter
    // it is the radio's; three in a row, as elrs-pocket counts them (src/radio/main.cpp, `halves`: one or two can be damaged ones), and then up to a sync packet
    // after two of their times (the sets can change places at one: the odd counters may have only the first set up to the next, and an armed radio may send none). Then, and with 16, nothing of the link goes on, its sticks and arm in the list neither: they are in every other packet only, and would stand still
    if (four && packet_type(p.full) == kSticks && p.full[0] & 0x40 && (seed_of(p.bytes) ^ p.seed) & 1) {
      l.halves = p.t_utc < l.half + 1 ? l.halves + 1 : 1, l.half = p.t_utc;
      if (l.halves > 2)
        l.twelve = true, l.more = p.t_utc + kMore;
    }
    if (four && (l.sixteen || l.twelve)) {
      std::fill_n(l.out.sticks, 4, -1), std::fill_n(l.out.steady, 4, -1), l.out.arm = l.out.steady_arm = -1, l.steady.three.clear();
      return false;
    }
    return l.told && (four ? p.type : packet_type(p.full)) == kSticks && l.unpacker.full(p.full, l.sixteen, ch);
  }
  return p.type == kSticks && (l.told || !four) && l.unpacker.packet(p.bytes, l.told ? p.nonce : -1 /* (how many bits a "wide" switch has goes by the ratio) */, l.ratio, p.seed, ch, l.sixteen);
}

void ElrsLinks::add(const std::vector<studio::elrs::Packet> &pk, double t_utc, int channels, bool unread) {
  std::lock_guard<std::mutex> g(_m);
  if (t_utc < _scanned - 0.1) // (the clock was set back: what was before is not to come)
    for (auto &[id, l] : _links)
      l.recent.clear(), l.last = std::min(l.last, t_utc), l.answered = std::min(l.answered, t_utc);
  if (tap && !pk.empty())
    tap(pk);
  if (const int f = followed; f >= 0)
    _flown = f;
  const int picked = wanted;
  _scanned = t_utc, _fed_at = now_s(), _channels = channels, _unread = unread;
  for (studio::elrs::Packet p : pk) {
    // An adapter that begins anew can take one with "wide" switches for another, until its next sync packet (Scanner): the one that is known, then
    if (const auto own = _links.find(p.seed); p.type == studio::elrs::kSticks && p.ota == 3 && (own == _links.end() || !own->second.named))
      for (const auto &[id, l] : _links)
        if (l.named && !((id ^ p.seed) & ~0x700)) {
          p.seed = id;
          break;
        }
    auto [it, fresh] = _links.try_emplace(p.seed);
    State &l = it->second;
    if (fresh) {
      l.out.id = p.seed;
      _order.push_back(p.seed);
    }
    // One of ExpressLRS 4 whose counter is 0 reads as its link's own seed, and the Scanner hands it on without a version when it has lost count of the
    // link (a hole of two slots): with the type it was sent with, which is "sticks" for a receiver's answer too. Of a link of 4 only what is named so
    if (p.ota == 4)
      l.four = true;
    else if (l.four)
      continue;
    if (l.out.rate == p.rate_hz)
      l.other = 0;
    else if (!fresh && ++l.other < 3) // (a wrong decode)
      continue;
    else // (set anew at the transmitter: nothing said before counts)
      l.other = 0, l.out.rate = p.rate_hz, l.out.mode.clear(), l.out.battery = l.out.gauged = l.out.metered = l.out.heard = false, l.out.most_volts = 0, l.frame.clear(), l.want = 1, l.gaps.clear(), l.unpacker.forget(), l.told = false, l.halves = 0, l.twelve = false;
    if (p.t_utc > l.last + kLost) // (nothing was heard: that there was no second set says nothing either)
      l.unpacker.forget(), l.more = p.t_utc + kMore;
    const bool late = p.t_utc < l.last; // (the Scanner had it after the slot reader had the next one)
    l.last = std::max(l.last, p.t_utc);
    const int type = p.type;
    if (type == studio::elrs::kSync && p.ota == 3 && !std::exchange(l.named, true)) // (what was read of it before, with "wide" switches as another's: Scanner)
      std::erase_if(_order, [&](uint16_t id) { return id != p.seed && !((id ^ p.seed) & ~0x700) && !_links[id].named && _links.erase(id); });
    l.recent.push_back({p.t_utc, type, p.db});
    if (type == studio::elrs::kSticks) {
      studio::elrs::sticks_of(p.bytes, l.out.sticks);
      l.out.arm = (p.bytes[6] & 0x80) != 0;
      l.out.sticks_at = _fed_at;
      l.steady.add(l.out);
    } else if (type == studio::elrs::kTelemetry) {
      if (p.t_utc - l.answered > kSilent)
        forget_answers(l);
      l.answered = p.t_utc;
      telemetry(l, p);
    }
    RcChannels c{true, {}, l.out.dbm, l.out.lq};
    if (!late && channels_of(l, p, c.ch) && channels_to && picked != kNobody && p.seed == (picked >= 0 ? picked : _flown))
      channels_to(c);
  }
}

void ElrsLinks::clear() {
  std::lock_guard<std::mutex> g(_m);
  _links.clear(), _order.clear();
  _channels = 0, _unread = false, followed = _flown = -1;
}

int ElrsLinks::flown() const {
  std::lock_guard<std::mutex> g(_m);
  const int picked = wanted;
  return picked >= 0 ? picked : picked == kNobody ? -1 : _flown;
}

bool ElrsLinks::unread() const {
  std::lock_guard<std::mutex> g(_m);
  return _unread;
}

int ElrsLinks::channels() const {
  std::lock_guard<std::mutex> g(_m);
  return _channels;
}

std::vector<ElrsLink> ElrsLinks::list() {
  std::lock_guard<std::mutex> g(_m);
  // the links' clock: how far the scanning has got, or with none for half a second (stopped), the system's
  const double wall = now_s(), now = std::abs(wall - _fed_at) > 0.5 ? wall : _scanned;
  const int f = followed;
  std::vector<ElrsLink> v;
  for (auto o = _order.begin(); o != _order.end();) {
    State &l = _links[*o];
    if (now - l.last > kGone) {
      _links.erase(*o);
      o = _order.erase(o);
      continue;
    }
    ++o;
    while (!l.recent.empty() && l.recent.front().t < now - 2)
      l.recent.pop_front();
    float db = 0;
    int n = 0, sent = 0; // (sent: its own of these 2 s)
    for (const Recent &r : l.recent)
      if (r.type != studio::elrs::kTelemetry && ++sent && r.t >= now - 1)
        db += r.db, n++;
    l.out.db = n ? db / static_cast<float>(n) : NAN;
    // (where the receiver answers nothing comes from the radio; not known: every packet that came, of all there is room for)
    l.out.ratio = l.told ? l.ratio : 0;
    const double own = l.out.ratio > 1 ? 1 - 1.0 / l.out.ratio : 1;
    l.out.seen = std::min(100, static_cast<int>(std::lround(100.0 * (own < 1 ? sent : static_cast<int>(l.recent.size())) / (2.0 * own * l.out.rate))));
    l.out.lost = now - l.last > (_channels >= 10 && (f < 0 || f == *(o - 1)) ? kLost : kLostFew); // (a 50 Hz link can be on unheard channels for seconds, and beside the one that is followed they are heard a part of the time)
    if (now - l.answered > kSilent)
      forget_answers(l);
    v.push_back(l.out);
  }
  return v;
}

} // namespace fpv
