// SPDX-License-Identifier: GPL-2.0-only
// An AIC8800D80, the Wi-Fi of a small board (Radxa Zero 3W), as a receiver for analog video, or for ExpressLRS in Digital and Sim: 20 MS/s, one antenna. waybeam-sdr's aic8800/ has its
// driver, its firmware and the scripts that switch it from Wi-Fi and back; they are looked for in a folder aic8800/ beside fpvnow. Its packets go to
// the decoder as they are (aic_samples.h): that processor has no time to spare for wsdr::Receiver's words.
#pragma once
#include <atomic>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include "card.h"
#include "elrs_hopper.h"
#include "mt_mode.h"

namespace fpv {

struct PciFeed;
struct BankSink;

class AicCard : public Card {
public:
  static bool there(); // the chip, with either driver
  AicCard();
  ~AicCard() override;
  bool on() const override;
  bool elrs_in_analog() const override { return false; }
  std::unique_ptr<Adapter> open(int slot, double gain_db, const kp::PictureOpts &opts, Picture &pic) override;
  void want(bool sdr) override;
  bool settle() override;
  std::string words() const override;

private:
  void run();  // (_run) the chip's packets to the Adapter, while there is one
  void end();  // ... over
  bool over(); // a switch under way has ended, just now
  MtMode _mode{"aic8800", "aic8800/ has to be beside fpvnow (docs/build.md)"};
  bool _ours = false, _switching = false; // (ours: switched from Wi-Fi here, whole or half way)
  std::unique_ptr<PciFeed> _feed;         // what the decoder wants, and the count of its banks (none of them in there)
  std::shared_ptr<BankSink> _sink;        // ... which go straight to it
  std::atomic<bool> _stop{false}, _failed{false};
  mutable std::mutex _m;
  std::string _said; // why it stopped by itself
  std::deque<ElrsHopper::Tune> _hops; // (_m) asked for by the decoder, for _run
  std::thread _run;
};

} // namespace fpv
