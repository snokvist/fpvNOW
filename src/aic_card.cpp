// SPDX-License-Identifier: GPL-2.0-only
#include "aic_card.h"

#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <optional>
#include <stdexcept>

#include "aic8800.h"
#include "aic_tuner.h"
#include "decode.h"
#include "pci_feed.h"
#include "receiver.h"

namespace fpv {
namespace {

using Rx = wsdr::Aic8800Rx;
constexpr double kFs = 20e6;
constexpr size_t kBank = Rx::kPacket; // (1.5 ms. In quarters each of the three threads was woken four times as often: this processor has no time for it)
static_assert(Rx::kPacket % kBank == 0 && kBank % 16 == 0);

// sdr-up.sh has begun, and sdr-down.sh has not been (its chip.sh)
bool switched() { return access("/run/modprobe.d/aic8800-sdr.conf", F_OK) == 0; }

// When a sample was taken, from when its packet was read: the packet that came the soonest after its samples says how the two clocks stand
// (forgotten at 50 us a second: they do not run alike)
struct SampleClock {
  double off = 1e18, last = 0;
  double at(uint64_t end, double now) {
    off = std::min(off + 50e-6 * (now - last), now - static_cast<double>(end) / kFs);
    last = now;
    return off + static_cast<double>(end) / kFs;
  }
};

} // namespace

bool AicCard::there() {
  if (Rx::present())
    return true;
  std::error_code ec;
  for (std::filesystem::directory_iterator it("/sys/bus/sdio/devices", ec), end; !ec && it != end; it.increment(ec)) {
    std::string maker, id;
    std::getline(std::ifstream(it->path() / "vendor"), maker), std::getline(std::ifstream(it->path() / "device"), id);
    if (maker == "0xc8a1" && id == "0x0082")
      return true;
  }
  return false;
}

AicCard::AicCard() : Card("AIC8800D80", "AIC", "the whole band, 20 MHz at a time: it follows one link, of ExpressLRS 3 or 4"), _feed(new PciFeed), _sink(std::make_shared<BankSink>()) { // (not cleared: its room for banks is never touched)
  _feed->want_hz = 5805e6, _feed->want_igi = -1, _feed->put = 0;
  _ours = switched(); // (left so by an fpvNOW that was killed: Wi-Fi comes back at the end of this one)
}

AicCard::~AicCard() {
  end();
  _mode.wait(); // (a switch under way: its end)
  over();
  if (!_ours)
    return;
  _mode.start(false);
  _mode.wait();
  if (_mode.state() == MtMode::State::Failed)
    std::fprintf(stderr, "%s did not switch back to Wi-Fi: %s\n", name.c_str(), _mode.message().c_str());
}

// (_ours: a system whose own Wi-Fi driver is this one has its devices from the start, with the chip still on Wi-Fi)
bool AicCard::on() const { return _ours && !_switching && !_failed && Rx::present(); }

void AicCard::end() {
  _stop = true;
  if (_run.joinable())
    _run.join();
}

void AicCard::want(bool sdr) {
  if (_switching)
    return;
  if (!sdr)
    end();
  else if (!on()) {
    end();
    const std::lock_guard l(_m);
    _said.clear();
  }
  if (sdr ? !on() : _ours) // (one that failed: from the start)
    _mode.start(sdr), _switching = true, _failed = false;
}

bool AicCard::over() {
  if (!_switching || _mode.state() == MtMode::State::Running)
    return false;
  _switching = false;
  _ours = switched();
  return true;
}

bool AicCard::settle() { return over() && _mode.state() == MtMode::State::Done; }

std::string AicCard::words() const {
  if (_mode.state() == MtMode::State::Running)
    return _mode.to_sdr() ? "Taking it from Wi-Fi ..." : "Giving it back to Wi-Fi ...";
  if (_mode.state() == MtMode::State::Failed)
    return (_mode.to_sdr() ? "It did not switch to receiving: " : "It did not switch back to Wi-Fi: ") + _mode.message();
  const std::lock_guard l(_m);
  return !_said.empty() ? _said : on() ? "" : "No Wi-Fi while used";
}

std::unique_ptr<Adapter> AicCard::open(int slot, double gain_db, const kp::PictureOpts &opts, Picture &pic) {
  end(); // (the last one's)
  auto a = std::make_unique<Adapter>(slot, *_feed, _sink, gain_db, opts, pic, true);
  a->hop = [this](ElrsHopper::Tune t) {
    const std::lock_guard l(_m);
    _hops.push_back(t);
  };
  _stop = false;
  _run = std::thread([this] { run(); });
  return a;
}

void AicCard::run() {
  raise_priority();
  pthread_setname_np(pthread_self(), "chip");
  Rx rx;
  std::optional<AicTuner> tuner; // (ExpressLRS: the stream goes along with a link)
  SampleClock clock;
  bool streams = false;
  int faults = 0;              // in a row
  uint32_t gen = 0, at = 0;    // the run's number; where the last bank was taken, MHz
  uint64_t seq = 0, next = 0;  // the next bank's number in it, and its first sample's
  double began = 0, came = 0;  // (steady_s) the stream's start, its last packet,
  double right = 0, asked = 0; // ... the last one at the frequency and the gain that are wanted, the last time these were asked for
  while (!_stop) {
    const auto mhz = static_cast<uint32_t>(std::lround(_feed->want_hz / 1e6));
    const int igi = _feed->want_igi;
    const unsigned gain = igi < 0 ? 255 : wsdr::Receiver::aic_gain(igi);
    try {
      if (!streams) {
        streams = true; // (a start that failed is stopped too)
        rx.start({.mhz = static_cast<double>(mhz), .gain = gain, .in_place = true, .renew = kAicRenew});
        began = came = right = asked = steady_s(), at = 0, clock = {};
      }
      Rx::Block b;
      const uint8_t *p = rx.next(b);
      const double t = steady_s();
      if (!p) {
        if (t - came > 1)
          throw std::runtime_error("no samples for 1 s");
        continue;
      }
      came = t;
      if (t - began > 5)
        faults = 0;
      const double from = clock.at(b.sample + b.samples, t) - b.samples / kFs + now_s() - t;
      const bool hops = mhz == ElrsHopper::kHome;
      if (!hops)
        tuner.reset();
      else if (!tuner && b.mhz == mhz && b.gain == gain) {
        tuner.emplace(rx), gen++, at = 0;
        const std::lock_guard l(_m);
        _hops.clear();
      }
      if (tuner) {
        right = t;
        tuner->block(b);
        wsdr::BankMeta m;
        m.fs = kFs, m.centre_hz = mhz * 1e6, m.gen = gen, m.seq = b.sample, m.t_utc = from;
        {
          const std::lock_guard l(_sink->m);
          if (!_sink->to)
            break;
          _sink->to->bank(p, b.samples, m, [] { return true; });
        }
        _feed->put.fetch_add(1, std::memory_order_relaxed);
        const std::lock_guard l(_m);
        for (; !_hops.empty(); _hops.pop_front())
          tuner->add(_hops.front());
        continue;
      }
      if (b.mhz == mhz && b.gain == gain) {
        right = t;
      } else if (t - right > 0.5) {
        throw std::runtime_error("it does not take " + std::to_string(mhz) + " MHz");
      } else if (t - asked > 0.03) { // (once more after a while: it refuses in the middle of somebody's Wi-Fi frame)
        asked = t;
        b.mhz != mhz ? rx.hop_now(mhz) : rx.set_gain(gain);
      }
      if (b.mhz != mhz || hops || b.samples != Rx::kPacket) // (from before the hop, or before the gain)
        continue;
      if (b.mhz != at || b.sample < next)
        gen++, seq = 0, at = b.mhz;
      else
        seq += (b.sample - next + kBank / 2) / kBank; // (lost, or missing around another gain)
      next = b.sample + Rx::kPacket;
      wsdr::BankMeta m;
      m.fs = kFs, m.centre_hz = b.mhz * 1e6, m.paths = 1, m.gen = gen;
      const std::lock_guard l(_sink->m);
      if (!_sink->to) // (it is closed)
        break;
      for (size_t k = 0; k < Rx::kPacket; k += kBank) {
        m.seq = seq++, m.t_utc = from + static_cast<double>(k) / kFs;
        _sink->to->bank(p + k, kBank, m, [] { return true; });
      }
      _feed->put.fetch_add(Rx::kPacket / kBank, std::memory_order_relaxed);
    } catch (const std::exception &e) {
      std::fprintf(stderr, "%s: %s\n", name.c_str(), e.what());
      tuner.reset(); // (before the stream's end)
      try {
        rx.stop();
      } catch (const std::exception &) {
      }
      streams = false;
      if (++faults >= 5 || !Rx::present()) {
        const std::lock_guard l(_m);
        _said = std::string("It stopped: ") + e.what(), _failed = true;
        break;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }
  }
  tuner.reset();
  try {
    rx.stop();
  } catch (const std::exception &e) {
    std::fprintf(stderr, "%s: %s\n", name.c_str(), e.what());
  }
}

} // namespace fpv
