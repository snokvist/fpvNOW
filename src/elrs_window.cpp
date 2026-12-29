// SPDX-License-Identifier: GPL-2.0-only
#include "elrs_window.h"

#include <algorithm>
#include <cmath>

namespace fpv {
using namespace studio::elrs;

void ElrsWindow::reset(double fs, int step) {
  _reach = fs / 2e6 - (fs > 15e6 ? 2.5 : fs > 8e6 ? 0.8 : 0.4); // (flat to 17 MHz at 40 MS/s)
  _beside = fs > 8e6 ? 1 : 0.35, _home = home(fs); // (5 MHz: four channels of each five, and no choice)
  _state = State::Waits, _link = -1, _step = step, _homing = false, _moves = 0, _count.fill(0), _orders.clear();
}

// (a channel at the very middle has the receiver's own carrier in it)
bool ElrsWindow::hears(int step, double mhz) const {
  const double d = std::abs(mhz - step_mhz(step));
  return d >= _beside && d <= _reach + 1e-3;
}

void ElrsWindow::leave(double) { _state = State::Waits, _homing = true, _orders.clear(); }

void ElrsWindow::sync(const Packet &p) {
  // Its UID: bytes 3 and 4 as they are, 5 from the seed (the packet's own is changed by the model match); byte 2 is not in it
  const int s = p.seed ^ 3;
  if (p.ota != 3 || ((s >> 8) ^ p.bytes[5]) & 0x3F || p.bytes[1] >= kHopLength)
    return;
  const Uid uid{0, 0, 0, p.bytes[4], p.bytes[5], static_cast<uint8_t>(s)};
  const Mode *m = mode_for(p.rate_hz);
  if (_state != State::Waits && m == _m && uid == _uid) {
    const long n = std::lround((p.t - _t) / _period);
    if (static_cast<uint8_t>(_nonce + n) == p.bytes[2] && (_index + hop_of(n)) % kHopLength == p.bytes[1])
      return; // as known
  }
  const bool same = uid == _uid && _state == State::Follows; // (the transmitter began anew: the order is the same one)
  Order known{};
  if (same)
    known = _orders[_which];
  _uid = uid, _m = m, _t = p.t, _period = m->slot_us * 1e-6, _nonce = p.bytes[2], _index = p.bytes[1], _wrong = 0, _planned = 0, _heard = p.t;
  if (same) {
    _orders = {known}, _which = 0;
    return;
  }
  _orders.resize(128); // (the generator drops the top bit: the other 128 are the same ones)
  for (int i = 0; i < 128; i++) {
    Uid u = uid;
    u[2] = static_cast<uint8_t>(i), _orders[static_cast<size_t>(i)] = hop_sequence(u);
  }
  _score.assign(128, 0), _seen = 0, _state = State::Learns;
}

void ElrsWindow::packets(const std::vector<Packet> &pk, int link, double now) {
  for (const Packet &p : pk)
    if (p.type == kSticks && p.ota != 4)
      if (int &c = _count[p.seed & 0x3FFF]; ++c > 1000)
        for (int &o : _count)
          o /= 2;
  int want = link;
  if (want < 0) { // (another one only when this one is gone, or by far the lesser)
    const auto most = std::max_element(_count.begin(), _count.end());
    want = *most == 0 ? -1 : _link >= 0 && _state != State::Waits && _count[static_cast<size_t>(_link & 0x3FFF)] * 4 > *most ? _link : static_cast<int>(most - _count.begin());
  }
  if (want != _link) {
    _link = want;
    if (_state != State::Waits)
      leave(now);
  }
  for (const Packet &p : pk) {
    if (p.seed != _link)
      continue;
    if (p.type == kSync)
      sync(p);
    if (_state == State::Waits || p.rate_hz != _m->rate_hz || p.type == kTelemetry)
      continue;
    const double n = std::round((p.t - _t) / _period), err = p.t - _t - n * _period;
    if (n < 0 || std::abs(err) > 0.3e-3)
      continue;
    const int ch = static_cast<int>(std::lround(p.mhz - 2400.4));
    const long hop = hop_of(static_cast<long>(n));
    if (_state == State::Learns) {
      if (p.type == kSync)
        continue;
      _seen++;
      for (size_t i = 0; i < _orders.size(); i++)
        _score[i] += channel(_orders[i], hop) == ch;
      const auto best = std::max_element(_score.begin(), _score.end());
      const int s = *best;
      // (another order fits 1 packet in 80. Images of a strong link on other channels fit none)
      if (s >= 6 && s * 4 >= _seen && std::count_if(_score.begin(), _score.end(), [&](int o) { return o > s - 4; }) == 1) {
        _which = static_cast<size_t>(best - _score.begin()), _state = State::Follows, _wrong = 0, _planned = hop;
      } else if (_seen > 200) {
        leave(now); // (none of them: the next sync packet begins it anew)
        continue;
      }
    } else if (channel(_orders[_which], hop) != ch) {
      if (_wrong += 1; _wrong > 60) // (a strong packet is heard on channels where nobody sent it, too: its images)
        leave(now);
      continue;
    } else {
      _wrong = std::max(0, _wrong - 4);
    }
    // the clock: slot n is the new 0
    _heard = std::max(_heard, p.t);
    const long k = static_cast<long>(n);
    _index = static_cast<int>((_index + hop) % kHopLength), _nonce = (_nonce + static_cast<int>(k % 256)) & 255;
    _t += n * _period + 0.2 * err;
    if (n > 0)
      _period = std::clamp(_period + 0.01 * err / n, _m->slot_us * 1e-6 * (1 - 1e-4), _m->slot_us * 1e-6 * (1 + 1e-4));
    _planned -= hop;
  }
  if (_state != State::Waits && now - _heard > (_state == State::Learns ? 3 * kLost : kLost))
    leave(now);
}

void ElrsWindow::plan(double now, std::vector<Move> &out) {
  if (_state != State::Follows) {
    if (_homing && _step != _home)
      out.push_back({now, _step = _home}), _moves++;
    _homing = false;
    return;
  }
  const Order &o = _orders[_which];
  for (long h = _planned + 1;; h++) {
    const long n = h * _m->hop_every - _nonce % _m->hop_every; // its first slot
    // Soon after the last packet before it: a receiver's answer comes 0.2 ms before its slot
    const double t = _t + static_cast<double>(n) * _period - (_period - _m->burst_s()) + 60e-6;
    if (t > now + kAhead)
      break;
    _planned = h;
    if (_t + static_cast<double>(n + _m->hop_every) * _period < now)
      continue;
    const double f = channel_mhz(channel(o, h));
    if (hears(_step, f))
      continue;
    // to where it can stay longest
    int best = -1, most = 0;
    for (int s = kFirst; s <= kLast; s++) {
      int k = 0;
      while (k < 40 && hears(s, channel_mhz(channel(o, h + k))))
        k++;
      if (k > most || (k == most && k > 0 && std::abs(step_mhz(s) - f) < std::abs(step_mhz(best) - f)))
        best = s, most = k;
    }
    if (best < 0) // (a narrow window: beside the carrier or not)
      best = std::clamp(static_cast<int>(std::lround((f - 2407) / 5)), kFirst, kLast);
    if (best != _step)
      out.push_back({std::max(t, now), _step = best}), _moves++;
  }
}

} // namespace fpv
