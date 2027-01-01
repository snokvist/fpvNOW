// SPDX-License-Identifier: GPL-2.0-only
#include "elrs_hopper.h"

#include <algorithm>
#include <cmath>

namespace fpv {
using namespace studio::elrs;

namespace {
constexpr double kPi = 3.14159265358979323846;
constexpr double kReach = 8.5;     // MHz to each side of the tuned frequency: what the receiver's own filter leaves whole
constexpr double kMargin = 0.2e-3; // s: before a packet begins it is there
constexpr size_t kDown = 4, kTaps = 2 * kDown; // 20 to 5 MS/s: two boxes of 0.2 us after each other, which let nothing through that would fold onto the channel
long hop_of(int nonce, long slot, const Mode &m) { return (nonce + slot) / m.hop_every - nonce / m.hop_every; }
} // namespace

ElrsHopper::ElrsHopper() { search(); }
ElrsHopper::~ElrsHopper() = default;

Follower::Status ElrsHopper::status() const { return _follower ? _follower->status() : Follower::Status{}; }
bool ElrsHopper::hears(int mhz, int channel) const { return std::abs(channel_mhz(channel) - mhz) <= kReach; }

void ElrsHopper::search() {
  _state = State::Waits, _follower.reset(), _plan.clear(), _in.clear(), _looked = 0, _orders.clear();
  _scan.reset(kFs, kHome * 1e6);
  _scan.gap();
}

void ElrsHopper::learn(const Packet &p) {
  if (p.type == kSync && p.ota != 4 && p.bytes[1] < kHopLength && !(((p.seed ^ 3) >> 8 ^ p.bytes[5]) & 0x3F)) {
    _n.syncs++;
    const bool known = _state == State::Learns && p.seed == _sync.seed && p.rate_hz == _sync.rate_hz;
    if (known) { // as it was said before?
      const long k = std::lround((p.t - _sync.t) / (_mode->slot_us * 1e-6));
      if (static_cast<uint8_t>(_sync.bytes[2] + k) == p.bytes[2] && (_sync.bytes[1] + hop_of(_sync.bytes[2], k, *_mode)) % kHopLength == p.bytes[1])
        return;
    }
    _sync = p, _mode = mode_for(p.rate_hz), _voted = 0, _votes = 0;
    _orders.resize(128), _score.assign(128, 0); // (the generator drops the top bit: the other 128 are the same ones)
    for (size_t i = 0; i < 128; i++)
      _orders[i] = hop_sequence({0, 0, static_cast<uint8_t>(i), p.bytes[4], p.bytes[5], static_cast<uint8_t>(p.seed ^ 3)});
    _state = State::Learns;
    return;
  }
  if (_state != State::Learns || p.seed != _sync.seed || p.rate_hz != _sync.rate_hz)
    return;
  const double s = (p.t - _sync.t) / (_mode->slot_us * 1e-6);
  const long k = std::lround(s), hop = hop_of(_sync.bytes[2], k, *_mode);
  if (k <= 0 || std::abs(s - static_cast<double>(k)) > 0.3 || hop == _voted) // (one vote a hop)
    return;
  _voted = hop, _votes++, _n.votes++;
  const auto place = static_cast<size_t>((_sync.bytes[1] + hop) % kHopLength);
  for (size_t i = 0; i < 128; i++)
    _score[i] += _orders[i][place] == std::lround(p.mhz - channel_mhz(0));
  const auto best = std::max_element(_score.begin(), _score.end());
  if (*best >= 3 && std::count_if(_score.begin(), _score.end(), [&](int o) { return o > *best - 2; }) == 1) {
    _n.learned_s = p.t - _sync.t;
    follow(p, k, {0, 0, static_cast<uint8_t>(best - _score.begin()), _sync.bytes[4], _sync.bytes[5], static_cast<uint8_t>(_sync.seed ^ 3)});
  } else if (_votes > 20) { // (none of them: the next sync packet begins it anew)
    _state = State::Waits;
  }
}

// From packet p on, `slots` after the sync packet
void ElrsHopper::follow(const Packet &p, long slots, const Uid &uid) {
  Packet q = _sync;
  q.bytes[1] = static_cast<uint8_t>((_sync.bytes[1] + hop_of(_sync.bytes[2], slots, *_mode)) % kHopLength);
  q.bytes[2] = static_cast<uint8_t>(_sync.bytes[2] + slots);
  _zero = _next, _made = 0, _in.clear();
  q.t = p.t - static_cast<double>(_zero - _base) / kFs;
  _channel = static_cast<int>(std::lround(p.mhz - channel_mhz(0))), _mhz = kHome;
  _follower = std::make_unique<Follower>(uid, kFs / kDown, 0, 3);
  _follower->begin(q);
  _state = State::Follows;
}

// The link's channel alone, in the middle of 5 MS/s
void ElrsHopper::narrow(const cf *x, size_t n, int mhz) {
  _in.insert(_in.end(), x, x + n);
  _out.clear();
  size_t i = 0;
  while (i + kTaps <= _in.size()) {
    while (!_plan.empty() && _plan.front().at <= _made) {
      _channel = _plan.front().channel, _plan.pop_front(), _n.hops++;
      _looked -= _looked > 0;
    }
    const uint64_t end = _plan.empty() ? ~0ull : _plan.front().at;
    const double w = -2 * kPi * (channel_mhz(_channel) - mhz) * 1e6 / kFs;
    cf h[kTaps];
    for (size_t k = 0; k < kTaps; k++)
      h[k] = cf(std::polar(static_cast<double>(kDown - std::min(kDown, k > kDown ? k - kDown : kDown - k)) / (kDown * kDown), w * (static_cast<double>(k) - kDown)));
    // (the phase goes on from a fixed point, so that it does not matter where a block begins)
    cf turn(std::polar(1.0, std::fmod(w * static_cast<double>(kDown) * static_cast<double>(_made % 5000000), 2 * kPi)));
    const cf step(std::polar(1.0, w * static_cast<double>(kDown)));
    for (size_t some = 0; some < 1024 && i + kTaps <= _in.size() && _made < end; some++, i += kDown, _made++) {
      float re = 0, im = 0;
      for (size_t k = 0; k < kTaps; k++) {
        const cf a = _in[i + k];
        re += a.real() * h[k].real() - a.imag() * h[k].imag(), im += a.real() * h[k].imag() + a.imag() * h[k].real();
      }
      _out.push_back({re * turn.real() - im * turn.imag(), re * turn.imag() + im * turn.real()});
      turn = {turn.real() * step.real() - turn.imag() * step.imag(), turn.real() * step.imag() + turn.imag() * step.real()};
    }
  }
  _in.erase(_in.begin(), _in.begin() + static_cast<long>(i));
}

void ElrsHopper::feed(const cf *x, size_t n, uint64_t sample, int mhz, std::vector<Slot> &slots) {
  if (!_began)
    _began = true, _base = _next = sample;
  const uint64_t lost = sample > _next ? sample - _next : 0;
  _next = sample + n;
  if (_state != State::Follows) {
    if (mhz != kHome) // (not yet back)
      return _scan.gap();
    if (lost)
      _scan.gap(lost);
    _found.clear();
    const double t = static_cast<double>(_next - _base) / kFs;
    _scan.feed(x, n, t, t, _found);
    for (const Packet &p : _found)
      if (_state != State::Follows)
        learn(p);
    return;
  }
  if (lost > static_cast<uint64_t>(0.2 * kFs))
    return search();
  _hops.clear();
  if (lost) { // (silence in their place: the follower counts its time by its samples)
    const std::vector<cf> none(lost);
    narrow(none.data(), lost, mhz);
    _follower->feed(_out.data(), _out.size(), slots, _hops);
  }
  narrow(x, n, mhz);
  _follower->feed(_out.data(), _out.size(), slots, _hops);
  for (const auto &h : _hops) {
    if (!h.at) // (lost)
      return search();
    _plan.push_back({h.at, h.channel});
  }
}

bool ElrsHopper::tune(Tune &t) {
  if (_state != State::Follows) {
    if (_mhz == kHome)
      return false;
    t = {0, _mhz = kHome}, _n.tunes++;
    return true;
  }
  while (_looked < _plan.size() && hears(_mhz, _plan[_looked].channel))
    _looked++;
  if (_looked >= _plan.size() || static_cast<double>(_plan[_looked].at) > static_cast<double>(_made) + kAhead * kFs / kDown)
    return false;
  // There, and as many of the next ones as fit beside it
  double lo = 1e9, hi = 0;
  for (size_t i = _looked; i < _plan.size(); i++) {
    const double f = channel_mhz(_plan[i].channel), l = std::min(lo, f), h = std::max(hi, f);
    if (h - l > 2 * kReach - 1)
      break;
    lo = l, hi = h;
  }
  _mhz = static_cast<int>(std::lround((lo + hi) / 2));
  const double quiet = _mode->slot_us * 1e-6 - _mode->burst_s(), begins = static_cast<double>(_plan[_looked].at) * kDown + std::min(2e-3, quiet / 2) * kFs; // (Follower: a hop is given in the middle of the silence, or 2 ms ahead)
  const double by = begins - kMargin * kFs;
  t = {by > static_cast<double>(_made * kDown) ? _zero + static_cast<uint64_t>(by) : 0, _mhz}, _n.tunes++;
  return true;
}

} // namespace fpv
