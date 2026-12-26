// SPDX-License-Identifier: GPL-2.0-only
#include "uart_sticks.h"

#include <chrono>
#include <cmath>
#include <utility>

#include "decode.h" // now_s

namespace fpv {

UartSticks::UartSticks(std::function<std::vector<std::string>()> where, bool thread) : _port(std::move(where)) {
  if (thread)
    _thread = std::thread([this] {
      std::unique_lock l(_m);
      while (!_end) {
        if (!_on) {
          _wake.wait(l);
          continue;
        }
        l.unlock();
        tick(now_s());
        l.lock();
        _wake.wait_for(l, std::chrono::milliseconds(25), [this] { return _end; });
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
