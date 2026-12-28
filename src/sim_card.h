// SPDX-License-Identifier: GPL-2.0-only
// A simulator in place of a receiver (--sim): it connects to a socket here (sim/protocol.h) and gives the samples a
// receiver would have of its quad's transmitter. A Card that is always on: with no simulator, or one that stands still, it gives
// noise, as a receiver has with no transmitter. A thread of its own copies the samples into a feed of fpvNOW's own: what the
// simulator writes afterwards, or does to its memory, reaches no decoder.
#pragma once
#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include "card.h"
#include "crsf_serial.h"

namespace fpv {

struct PciFeed;
struct BankSink;

class SimCard : public Card {
public:
  // "@name"; throws when it is taken. real: the computer's own card, which goes back to Wi-Fi meanwhile
  explicit SimCard(const std::string &socket, Card *real = nullptr);
  ~SimCard() override;
  bool on() const override { return true; }
  std::unique_ptr<Adapter> open(int slot, double gain_db, const kp::PictureOpts &opts, Picture &pic) override;
  void want(bool) override {}
  bool settle() override; // (the real one's: there is none here)
  std::string words() const override; // "": a simulator is there
  std::string game() const override;  // its name; "": none
  void waits(std::string words);      // what words() says while there is none
  bool wide() const override { return _wide; }
  void sticks(const RcChannels &c);   // to the simulator, if there is one (any thread; never waits)

private:
  void run();
  Card *const _real;
  int _listen = -1;
  std::unique_ptr<PciFeed> _feed; // the decoder's: what it wants, and the count of its banks (none of them in there)
  std::shared_ptr<BankSink> _sink; // ... which go straight to it
  std::atomic<bool> _stop{false}, _wide{false};
  mutable std::mutex _m;
  int _to = -1; // the simulator's socket, for sticks()
  std::string _game, _said, _waits = "Waiting for the game"; // (_said: why the last one was not taken)
  std::thread _thread;
};

} // namespace fpv
