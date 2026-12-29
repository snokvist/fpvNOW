// SPDX-License-Identifier: GPL-2.0-only
#pragma once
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
  // only_cu: no 8812BU (analog's, which are on the picture)
  void run(Card *card, const std::string &not_on, double gain_db, bool only_cu = false) {
    const double now = steady_s();
    if (_opening.valid()) {
      if (_opening.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
        return;
      _next = now + 2;
      try {
        _rx = _opening.get();
        _error.clear();
        std::fprintf(stderr, "ExpressLRS: %s listens\n", _rx->describe().c_str());
      } catch (const std::exception &e) {
        if (_error != e.what())
          std::fprintf(stderr, "ExpressLRS: %s\n", e.what());
        _error = e.what();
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
        a->listen_elrs(&_links);
        return a;
      };
      if (card)
        return listens(card->open(0, gain_db, {}, _none));
      std::string why = "ELRS needs an RTL8812BU or RTL8812CU as the second adapter";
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
  void close() {
    _stop = true; // (its wait for USB 3)
    if (_opening.valid())
      _opening.wait(), _opening = {};
    _rx.reset();
    _error.clear(), _next = 0;
  }
  void set_gain(double db) {
    if (_rx)
      _rx->set_gain(db);
  }
  bool on() const { return _rx != nullptr; }
  std::string words(const ElrsView &v) const { return _rx ? v.adapter_words(_rx->lost_banks()) : _error.empty() ? "Starting" : _error; }

private:
  Picture _none; // (an adapter's fields go to one: it gives none here)
  ElrsLinks &_links;
  std::atomic<bool> _stop{false};
  std::unique_ptr<Adapter> _rx;
  std::string _error;
  double _next = 0;
  std::future<std::unique_ptr<Adapter>> _opening; // (last: waited for before what it uses goes)
};

} // namespace fpv
