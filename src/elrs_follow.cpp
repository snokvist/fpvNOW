// SPDX-License-Identifier: GPL-2.0-only
#include "elrs_follow.h"

#include <algorithm>
#include <bitset>
#include <cmath>
#include <utility>

namespace studio::elrs {

std::array<uint8_t, kHopLength> hop_sequence(const Uid &u, int ota) {
  // The firmware's: three blocks of all channels, each beginning with the sync channel and otherwise shuffled by its
  // generator, seeded with the UID's last four bytes and the OTA version
  uint32_t s = static_cast<uint32_t>(u[2]) << 24 | static_cast<uint32_t>(u[3]) << 16 | static_cast<uint32_t>(u[4]) << 8 | (u[5] ^ static_cast<uint32_t>(ota));
  const int sync = ota == 4 ? kSyncChannel4 : kSyncChannel;
  std::array<uint8_t, kHopLength> q;
  for (int i = 0; i < kHopLength; i++) {
    const int k = i % kChannels;
    q[static_cast<size_t>(i)] = static_cast<uint8_t>(k == 0 ? sync : k == sync ? 0 : k);
  }
  for (int i = 0; i < kHopLength; i++)
    if (i % kChannels) {
      s = (214013 * s + 2531011) & 0x7FFFFFFF;
      std::swap(q[static_cast<size_t>(i)], q[static_cast<size_t>(i / kChannels * kChannels) + (s >> 16) % (kChannels - 1) + 1]);
    }
  return q;
}

struct Follower::Impl {
  Uid uid;
  double fs, off;
  const int only; // the version asked for; 0: either
  const std::array<uint8_t, kHopLength> seq3, seq4;
  int ota = only ? only : 3; // the link's version
  std::vector<std::complex<float>> ring, x;
  uint64_t have = 0;
  Scanner scan;
  std::vector<Packet> found;

  const Mode *m = nullptr; // the link's rate; none: not locked
  std::unique_ptr<Demod> demod;
  std::vector<int> syms;
  const uint16_t own16_3, own16_4, own3, own4; // the phrase's seeds in both versions: all 16 bits, and the 14 of the packets of 8 bytes
  uint16_t seed = 0;
  int nonce0 = 0, index0 = 0, ratio = 0, switches = 0, model = -1;
  long k = 0;                 // the next slot, counted from the sync packet's
  // ExpressLRS 4, whose answers have no type of their own:
  bool sure = true;            // no sync packet can have been missed since the last one read: `ratio` holds
  int was = 0;                 // the ratio before, if its receiver answered more often then: it may not know yet
  double was_until = 0;        // ... until this sample
  bool restarted = false;      // a sync packet that says another place in the order: the radio began anew
  double at = 0, period = 0;  // where slot k begins, in samples; from one to the next
  long planned = 0;           // the last hop given, counted from the sync packet's channel
  uint64_t heard = 0;
  double there = 0; // from this sample on the receiver is where it was told to be: the first hops come late
  std::bitset<100> last;
  size_t in_last = 0;
  Status st;

  Impl(const Uid &u, double f, double o, int v) : uid(u), fs(f), off(o), only(v), seq3(hop_sequence(u, 3)), seq4(hop_sequence(u, 4)), ring(size_t{1} << 20),
    own16_3(static_cast<uint16_t>((u[4] << 8 | u[5]) ^ 3)), own16_4(static_cast<uint16_t>((u[4] << 8 | u[5]) ^ 4 << 8)), own3(own16_3 & 0x3FFF), own4(own16_4 & 0x3FFF) {
    const uint8_t none[kFullBytes] = {0};
    uint8_t some[kBytes];
    from_full(none, some); // (its table takes some 0.1 s the first time: not while packets come in)
    only ? scan.expect(only == 4 ? own4 : own3) : scan.expect(own3, own4);
    search();
  }

  void search() {
    m = nullptr, st.locked = false;
    scan.reset(fs, channel_mhz(waits_on(only)) * 1e6 - off);
    scan.gap();
  }
  long hop_of(long slot) const { return (nonce0 + slot) / m->hop_every - nonce0 / m->hop_every; }
  int channel(long hop) const { return (ota == 4 ? seq4 : seq3)[static_cast<size_t>((index0 + hop) % kHopLength)]; }
  // (The low 6 bits of the UID's last byte are changed by the radio's model match. The seed, which is made of the same byte, is not: it says whose it is)
  // The version it is a sync packet of this link in; 0: it is none. (ExpressLRS 4 does not say the UID's byte 3)
  int ours(const uint8_t *b, uint16_t q) const {
    if (b[5] != uid[4] || ((b[6] ^ uid[5]) & 0xC0))
      return 0;
    return q == own3 && b[4] == uid[3] ? 3 : q == own4 ? 4 : 0;
  }
  // One to begin with: one of 4 also has to say the rate and the channel it was heard at. (Before the radio goes to another rate its sync packets
  // name that one: they are not begun with, and it goes on with the next ones)
  int begins(const Packet &p) const {
    const int v = p.type == kSync ? ours(p.bytes, p.seed) : 0;
    if ((v && p.bytes[1] >= kHopLength) || (only && v != only))
      return 0;
    return v == 4 && (p.bytes[3] != number4(p.rate_hz) || seq4[p.bytes[1]] != std::lround(p.mhz - channel_mhz(0))) ? 0 : v;
  }
  void take_sync(const uint8_t *b) {
    const uint8_t how = b[ota == 4 ? 4 : 3];
    const int r = how >> 1 & 7, changed = b[6] ^ uid[5];
    const int before = ratio;
    ratio = r ? 1 << (8 - r) : 0, model = changed ? ~changed & 63 : -1;
    // (4: before the radio goes to another rate, it says that one's switch mode already. 3 is none)
    if (const int to = (how & 1) | (ota == 4 ? how >> 7 << 1 : 0); ota == 3 || (to < 3 && b[3] == number4(m->rate_hz)))
      switches = to;
    sure = true;
    if (before && (!ratio || ratio > before)) // (of two such changes the one with more answers counts)
      was = at < was_until ? std::min(was, before) : before, was_until = at + kWas * fs;
  }

  // here: the receiver is on the packet's channel already
  void lock(const Packet &p, int version, bool here = false) {
    ota = version, m = mode_for(p.rate_hz);
    demod = std::make_unique<Demod>(*m, fs);
    seed = p.seed, index0 = p.bytes[1], nonce0 = p.bytes[2];
    ratio = switches = 0, restarted = false;
    period = m->slot_us * 1e-6 * fs, at = p.t * fs + period;
    was = 2, was_until = at + kWas * fs; // (its receiver may be behind already)
    take_sync(p.bytes);
    k = 1, begun = false, heard = have, there = 0;
    planned = !here && ota == 4 && channel(0) != waits_on(only) ? -1 : 0; // (4: it is still beside this hop's channel)
    last.reset(), in_last = 0;
    st = {true, ota, p.rate_hz, ratio, 0, 0, 0, 0, st.locks + 1};
  }

  // Hops to come: from the last one already due on. In the middle of the silence before the packet, at most 2 ms ahead of it
  void plan(std::vector<Hop> &hops) {
    const double early = std::min(2e-3 * fs, (period - m->burst_s() * fs) / 2);
    const long due = hop_of(k);
    for (long h = std::max(planned + 1, due); h < due + kMaxAhead; h++) {
      const long slot = h * m->hop_every - nonce0 % m->hop_every; // its first
      const double t = at + static_cast<double>(slot - k) * period - early;
      if (t > static_cast<double>(have) + 0.35 * fs)
        break;
      if (t < static_cast<double>(have)) // (it is told now, and some 20 ms go by until it is done)
        there = static_cast<double>(have) + 0.02 * fs;
      hops.push_back({t > 1 ? static_cast<uint64_t>(t) : 1, channel(h)});
      planned = h;
    }
  }

  // ExpressLRS 4: can the radio have sent a sync packet in slot k? As a rule on the sync channel, but one that says a new ratio on any, in a
  // hop's second or third slot
  bool may_be_sync() const { return ota == 4 && ((nonce0 + k) % m->hop_every == 1 || (nonce0 + k) % m->hop_every == 2 || channel(hop_of(k)) == kSyncChannel4); }

  // Slot k's packet while it comes in: the demodulator goes along with it, so that it is read right after its end
  static constexpr double kSpare = 0.5e-3; // s, before it and after
  // A receiver answers some time after the packet before has ended, so before the slot's own time: measured 0.22 ms at 250 Hz. The gap between two
  // packets is what differs from rate to rate, so by that about 0.18 ms at 333 Hz, more at the slower ones, and next to nothing at 500 Hz
  static constexpr double kEarly = 0.1e-3; // s: earlier than this it is an answer
  bool by_time() const { return m->rate_hz < 500; } // that is enough
  static constexpr double kWas = 12;   // s in which a receiver surely has heard of a new ratio (one that misses two sync packets: they come every 5 s)
  bool begun = false;
  uint64_t from = 0; // the first sample taken
  size_t got = 0;
  size_t inside = 0, inside_to = 0, summed = 0; // the samples that are surely the packet's: their power
  double power = 0;
  Demod::Step step = Demod::Step::More;
  Demod::Info in;
  void take() {
    const double spare = kSpare * fs;
    if (!begun) {
      const double before = std::ceil(kSpare / m->symbol_s()) * m->symbol_s() * fs; // (whole symbols: Demod's windows lie on the preamble's then)
      from = static_cast<uint64_t>(std::max(0.0, at - before));
      const size_t n = static_cast<size_t>(m->burst_s() * fs + before + spare), head = static_cast<size_t>((m->preamble + 5) * m->symbol_s() * fs + before + spare);
      begun = true, got = 0, step = Demod::Step::More;
      inside = summed = static_cast<size_t>(1.5 * spare), inside_to = static_cast<size_t>(m->burst_s() * fs), power = 0;
      x.resize(n), demod->open(n, off, std::min(head, n), uid[5] & 1 ? Demod::Way::Usual : Demod::Way::Mirrored);
    }
    if (step != Demod::Step::More || have <= from + got)
      return;
    const size_t to = static_cast<size_t>(std::min<uint64_t>(have - from, x.size()));
    if (to - got < 1024 && to < x.size() - static_cast<size_t>(spare)) // (some 0.2 ms at a time until its end: each step costs a little of its own)
      return;
    for (; got < to; got++)
      x[got] = ring[(from + got) & (ring.size() - 1)];
    for (const size_t end = std::min(got, inside_to); summed < end;) { // (256 at a time in single precision)
      float p = 0;
      for (const size_t stop = std::min(end, summed + 256); summed < stop; summed++)
        p += std::norm(x[summed]);
      power += static_cast<double>(p);
    }
    step = demod->go_on(x.data(), got, syms, &in);
  }

  bool read(Slot &s) { // what take() came to
    const bool full = m->bytes == kFullBytes;
    // (sharp 0: a symbol of which nothing was heard, its samples lost. What Hamming made of such a packet has passed the CRC by chance)
    if (step != Demod::Step::Read || in.sharp <= 0 || !bytes_from_symbols(syms.data(), *m, full ? s.full : s.bytes, &s.fixed))
      return false;
    // (13 bytes: the CRC begins with all 16 bits of the seed, of which from_full says 14)
    // ExpressLRS 4: with the packet counter in it, but for a sync packet's
    const int counter = ota == 4 && packet_type(full ? s.full : s.bytes) != kSync ? s.nonce : 0;
    if (full && (from_full(s.full, s.bytes), crc16(s.full, 11, static_cast<uint16_t>((ota == 4 ? own16_4 : own16_3) ^ counter)) != (s.full[11] | s.full[12] << 8)))
      return false;
    // ExpressLRS 3 with "wide" switches: a stick packet's CRC takes in its place in the hop, from 1 on
    const int place = (nonce0 + k) % m->hop_every + 1;
    const uint16_t q = seed_of(s.bytes) ^ seed ^ counter;
    if (q != 0 && (ota == 4 || q != place << 8))
      return false;
    const double err = static_cast<double>(from) + in.first_sample - at;
    if (std::abs(err) > 0.3e-3 * fs) // (another one's with this phrase, or chance)
      return false;
    s.type = packet_type(s.bytes);
    if (s.type == kSync) {
      // (its CRC does not take in the counter, in 3 neither, so it has to say what is known: ExpressLRS's receivers begin anew too when it does not.
      // A radio whose counter went on by itself, or was begun anew on the same beat, would else be followed beside its slots for good)
      if (s.bytes[2] != s.nonce || s.bytes[1] != (index0 + hop_of(k)) % kHopLength) {
        restarted = ours(s.bytes, seed ^ q) == ota && (ota == 3 || s.bytes[3] == number4(m->rate_hz)) && s.bytes[1] < kHopLength && (ota == 4 ? seq4 : seq3)[s.bytes[1]] == s.channel;
        return false;
      }
    }
    if (s.telemetry) // (only for a radio whose counter went on: feed())
      return false;
    if (ota == 4 && s.type != kSync && s.nonce % 2 == 0) {
      if (std::abs(err) > kEarly * fs) { // (its receiver's: the ratio is another than thought)
        s.telemetry = true, sure = false;
        return false;
      }
      s.doubtful = !by_time() && (!sure || (at < was_until && s.nonce % was == 0));
    }
    if (!s.doubtful)
      at += 0.2 * err, period += 0.005 * err;
    s.cfo_hz = static_cast<float>(in.cfo_hz);
    if (s.type == kSticks)
      sticks_of(s.bytes, s.sticks);
    s.dbfs = static_cast<float>(10 * std::log10(power / static_cast<double>(inside_to - inside) + 1e-12));
    if (s.type == kSync && ours(s.bytes, seed ^ q) == ota)
      take_sync(s.bytes);
    s.model = model, s.switches = switches;
    return !s.doubtful;
  }

  void feed(const std::complex<float> *y, size_t n, std::vector<Slot> &slots, std::vector<Hop> &hops) {
    for (size_t i = 0; i < n; i++)
      ring[(have + i) & (ring.size() - 1)] = y[i];
    have += n;
    if (!m) {
      found.clear();
      scan.feed(y, n, static_cast<double>(have) / fs, 0, found);
      for (const Packet &p : found)
        if (const int v = begins(p))
          lock(p, v);
      if (!m)
        return;
    }
    for (;;) {
      Slot s;
      s.channel = channel(hop_of(k)), s.nonce = static_cast<uint8_t>(nonce0 + k);
      s.telemetry = ratio && s.nonce % ratio == 0;
      s.at = static_cast<uint64_t>(at);
      // (on the sync channel its receiver's slots too: of a radio whose counter went on a sync packet can lie there)
      const bool tuned = at >= there && planned >= hop_of(k), look = tuned && (!s.telemetry || s.channel == (ota == 4 ? kSyncChannel4 : kSyncChannel));
      if (look && static_cast<double>(have) >= at)
        take();
      // (its time is over, or it is there already)
      if (static_cast<double>(have) < at + (m->burst_s() + kSpare) * fs + 1 && !(look && begun && step == Demod::Step::Read))
        break;
      if (look) {
        s.ok = read(s);
        if (s.ok)
          heard = have;
        if (!s.telemetry && !s.doubtful) {
          st.sent++, st.read += s.ok;
          last <<= 1, last[0] = s.ok, in_last = std::min<size_t>(in_last + 1, 100);
        }
      }
      if (ota == 4 && !s.ok && !s.telemetry && !s.doubtful && may_be_sync())
        sure = false; // (until the next sync packet, however long: a radio whose telemetry is "disarmed" sends none once armed. No sign tells that from missed ones)
      if (restarted) // (who counts on from this slot counts right)
        s.nonce = s.bytes[2], s.telemetry = false;
      if (tuned)
        slots.push_back(s);
      if (restarted) { // that packet says all there is to know, as a receiver of ExpressLRS takes it: no search, which could wait 5 s for the next one
        Packet p{};
        std::copy(s.bytes, s.bytes + kBytes, p.bytes);
        p.type = kSync, p.seed = seed, p.rate_hz = m->rate_hz, p.t = (static_cast<double>(from) + in.first_sample) / fs;
        lock(p, ota, true);
        hops.push_back({0, channel(0)}); // (the hops told before are void)
        there = static_cast<double>(have) + 0.02 * fs;
        continue;
      }
      at += period, k++, begun = false;
    }
    if (static_cast<double>(have - heard) > kLostS * fs) {
      search();
      hops.push_back({0, waits_on(only)});
      return;
    }
    plan(hops);
  }
};

Follower::Follower(const Uid &uid, double fs, double off_hz, int only) : _d(std::make_unique<Impl>(uid, fs, off_hz, only)) {}
Follower::~Follower() = default;
void Follower::feed(const std::complex<float> *x, size_t n, std::vector<Slot> &slots, std::vector<Hop> &hops) {
  while (n) { // (in pieces: the ring holds 0.2 s)
    const size_t k = std::min<size_t>(n, 32768);
    _d->feed(x, k, slots, hops), x += k, n -= k;
  }
}
Follower::Status Follower::status() const {
  Status s = _d->st;
  s.tlm_ratio = _d->ratio, s.switches = _d->switches, s.model = _d->m ? _d->model : -1;
  s.quality = _d->in_last ? static_cast<int>(100 * _d->last.count() / _d->in_last) : 0;
  s.clock_ppm = _d->m ? (_d->period / (_d->m->slot_us * 1e-6 * _d->fs) - 1) * 1e6 : 0;
  return s;
}

} // namespace studio::elrs
