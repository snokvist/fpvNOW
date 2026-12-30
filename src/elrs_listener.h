// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <exception>
#include <future>
#include <memory>
#include <stdexcept>
#include <string>

#include "card.h"
#include "decode.h"
#include "elrs_view.h"
#include "usb_adapters.h"

namespace fpv {

// An adapter on ExpressLRS beside the picture: the computer's own card, or one on USB that the picture leaves free: an RTL8812CU first (at USB 2 it is
// of no use for analog), else an 8812BU. Opened on a thread of
// its own (it takes seconds: a switch to USB 3 too), and again when that failed or it went away
class Listener {
public:
  Listener(Sound &sound, Recorder &rec, ElrsLinks &links) : _none(1, false, rec, sound), _links(links) {}
  ~Listener() { close(); }
  // Often, while one is to listen: the card (on), or null: one on USB that is not at `not_on` (the link's: LinkProcess::port).
  // only_cu: no 8812BU (analog's, which are on the picture); one that keeps failing is tried less and less often then (every 30 s at most)
  void run(Card *card, const std::string &not_on, double gain_db, bool only_cu = false) {
    _closed = false;
    if (_leaving.valid() && !left())
      return;
    const double now = steady_s();
    if (_opening.valid()) {
      if (_opening.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
        return;
      _next = now + 2;
      try {
        _rx = _opening.get();
        _error.clear(), _wait = 2;
        std::fprintf(stderr, "ExpressLRS: %s listens\n", _rx->describe().c_str());
      } catch (const std::exception &e) {
        if (_error != e.what())
          std::fprintf(stderr, "ExpressLRS: %s\n", e.what());
        _error = e.what();
        if (only_cu)
          _next = now + _wait, _wait = std::min(30., 2 * _wait);
      }
    }
    if ((_rx && !_rx->lost()) || now < _next) // (one that fails at once: not again at once)
      return;
    if (_rx)
      _error = "It is gone: check its cable";
    _stop = false;
    _opening = std::async(std::launch::async, [this, card, not_on, gain_db, only_cu, gone = std::move(_rx)]() mutable {
      gone.reset();
      const auto listens = [&](std::unique_ptr<Adapter> a) {
        if (a->too_slow_for_elrs())
          throw std::runtime_error("Its USB connection is too slow: plug it in without a hub");
        if (!_stop) // (else its links would come after they were cleared)
          a->listen_elrs(&_links);
        return a;
      };
      if (card)
        return listens(card->open(0, gain_db, {}, _none));
      std::string why = only_cu ? "It is gone: check its cable" : "ELRS needs an RTL8812BU or RTL8812CU as the second adapter";
      for (const Plugged &p : plugged_8812cus(true))
        try {
          if (p.place() != not_on && !_stop)
            return listens(std::make_unique<Adapter>(0, wsdr::kPid8812cu, &p, 0, true, gain_db, kp::PictureOpts{}, _none));
        } catch (const std::exception &e) {
          why = e.what();
        }
      if (only_cu)
        throw std::runtime_error(why);
      for (const Plugged &p : usb3_8812bus({not_on}, _stop))
        try {
          if (!_stop)
            return listens(std::make_unique<Adapter>(0, wsdr::kPid8812bu, &p, 0, true, gain_db, kp::PictureOpts{}, _none));
        } catch (const std::exception &e) {
          why = e.what();
        }
      throw std::runtime_error(why);
    });
  }
  void soon() { _next = 0, _wait = 2; } // (something on USB changed)
  // As close(), but it goes on by itself: the open and the close of an adapter take seconds, and the picture is not to wait
  void leave() {
    if (_rx || _opening.valid()) {
      _stop = true;
      if (_rx)
        _rx->park();
      _leaving = std::async(std::launch::async, [o = std::move(_opening), rx = std::move(_rx)]() mutable {
        if (o.valid())
          o.wait(), o = {};
        rx.reset();
      });
    }
    _error.clear(), _next = 0, _wait = 2;
  }
  bool leaving() const { return _leaving.valid(); } // (until left() has said so)
  bool left() { // leave() has ended (said once)
    if (!_leaving.valid() || _leaving.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
      return false;
    _leaving = {};
    return true;
  }
  // Often, for a viewer that is to end: as leave(). True: it has, so close() takes no time (else some 7 s, for one just being opened)
  bool let_go() {
    leave();
    return !leaving() || left();
  }
  void close() {
    _stop = true; // (its wait for USB 3)
    if (_leaving.valid())
      _leaving.wait(), _leaving = {};
    if (_opening.valid())
      _opening.wait(), _opening = {};
    _rx.reset();
    _error.clear(), _next = 0, _closed = true;
  }
  void set_gain(double db) {
    if (_rx)
      _rx->set_gain(db);
  }
  bool on() const { return _rx != nullptr; }
  // While it does not listen: it is being opened (MEASURED: 7 s for an 8812CU, and one let go of is closed first), or why not
  std::string deaf(const Settings &s) const { return _error.empty() && !_closed ? "The adapter is starting: this takes about 10 s" : ElrsView::deaf(s); }
  std::string words(const ElrsView &v) const { return _rx ? v.adapter_words(_rx->lost_banks()) : !_error.empty() ? _error : _closed ? "Waits for the link" : "Starting"; }

private:
  Picture _none; // (an adapter's fields go to one: it gives none here)
  ElrsLinks &_links;
  std::atomic<bool> _stop{false};
  std::unique_ptr<Adapter> _rx;
  std::string _error;
  bool _closed = false; // (close() was last: nothing is being opened)
  double _next = 0, _wait = 2;
  std::future<std::unique_ptr<Adapter>> _opening; // (last: waited for before what it uses goes)
  std::future<void> _leaving;
};

} // namespace fpv
