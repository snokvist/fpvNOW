// SPDX-License-Identifier: GPL-2.0-only
// The computer's own Wi-Fi card as a receiver, where it is one fpvNOW knows: in the menu's Signal tab with the jobs it can
// do, taken from Wi-Fi for as long as it has one, then given back. The viewers share it.
#pragma once
#include <memory>
#include <string>

#include "../external/wsdr-studio/src/kp/line_quality.h"

namespace fpv {

class Adapter;
class Picture;

class Card {
public:
  virtual ~Card() = default; // (back to Wi-Fi first)
  virtual std::string name() const = 0;
  virtual std::string tag() const = 0; // its figures' name over the picture
  virtual bool elrs() const = 0;       // it can listen for ExpressLRS
  virtual bool on() const = 0;         // it receives for fpvNOW now, not Wi-Fi
  virtual std::unique_ptr<Adapter> open(int slot, double gain_db, const kp::PictureOpts &opts, Picture &pic) = 0; // (on; parked until its job; throws)
  virtual void want(bool on) = 0;      // (its Adapter closed first, for Wi-Fi). One that failed: tried again at the next call
  virtual bool settle() = 0;           // often: true once when a switch is over and went well
  // The Signal tab's
  std::string title() const { return name() + (on() ? "" : " \xc2\xb7 Wi-Fi mode"); }
  virtual std::string words() const = 0; // why it has no job done now; "": it is on
  virtual std::string idle_words() const = 0;
};

std::unique_ptr<Card> find_card(); // null: none

} // namespace fpv
