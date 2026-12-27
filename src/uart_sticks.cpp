// SPDX-License-Identifier: GPL-2.0-only
#include "uart_sticks.h"

#include <poll.h>

#include <chrono>
#include <cmath>
#include <utility>

#include "decode.h" // boot_s, raise_priority

namespace fpv {

UartSticks::UartSticks(std::function<std::vector<std::string>()> where, bool thread) : _port(std::move(where)) {
  if (thread)
    _thread = std::thread([this] {
      raise_priority();
      std::unique_lock l(_m);
      while (!_end) {
        if (!_on) {
          _wake.wait(l);
          continue;
        }
        l.unlock();
        tick(boot_s()); // (not the system clock: set in flight, it would make the radio lost for a moment, and a game's quad fall)
        l.lock();
        if (pollfd p{_port.fd(), POLLIN, 0}; p.fd < 0) {
          _wake.wait_for(l, std::chrono::milliseconds(25), [this] { return _end; });
        } else { // (a port closed meanwhile, or a new one by its number: a look for nothing)
          l.unlock();
          poll(&p, 1, 25);
          l.lock();
        }
      }
    });
}

UartSticks::~UartSticks() {
  {
    const std::lock_guard l(_m);
    _end = true;
  }
  _wake.notify_all();
  if (_thread.joinable())
    _thread.join();
}

void UartSticks::set(bool on, bool steers) {
  const std::lock_guard l(_m);
  if (!on && _on)
    _port.close(), _state = {};
  if (!on || !steers)
    _sticks = {}, _state.nav.reset(), _state.wait = 0;
  if (on && !_on)
    _state.words = _port.words(0), _wake.notify_all();
  _on = on, _steers = on && steers;
}

void UartSticks::tick(double now) {
  const std::lock_guard l(_m);
  if (!_on)
    return;
  const ElrsLink *link = _port.read(now);
  _state.link = link ? std::optional(*link) : std::nullopt;
  _state.words = _port.words(now);
  if (const auto nav = _sticks.step(_steers ? link : nullptr, now); nav && _state.nav != Nav::Close)
    _state.nav = nav, _nav_at = now;
  _state.wait = _sticks.wait();
  if (const double t = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); link && !link->lost)
    _said_lost = 0;
  else if (_port.channels && t - _said_lost > 0.1)
    _said_lost = t, _port.channels({});
}

void UartSticks::pass_on(std::function<void(const RcChannels &)> out) {
  const std::lock_guard l(_m);
  _port.channels = std::move(out), _said_lost = 0;
}

UartSticks::State UartSticks::look(double now) {
  const std::lock_guard l(_m);
  State s = _state;
  _state.nav.reset();
  if (s.nav != Nav::Close && std::abs(now - _nav_at) > 0.15)
    s.nav.reset();
  return s;
}

} // namespace fpv
