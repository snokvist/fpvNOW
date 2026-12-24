// SPDX-License-Identifier: GPL-2.0-only
// What both viewers show of ExpressLRS: the links heard (the menu's ELRS tab), and the picked one's figures and sticks
// over the picture (the Ground OSD).
#pragma once
#include <string>

#include "card.h"
#include "elrs_links.h"
#include "settings.h"
#include "window.h"

namespace fpv {

class ElrsView {
public:
  ElrsLinks links; // (an Adapter's listen_elrs() feeds it)
  // Each overlay. listens: which adapter does, in the tab's words (rx2(), card()); "": none
  void show(Overlay &o, Settings &s, const std::string &listens);
  static std::string rx2() { return "RX2 listens at 40 MS/s: the middle half of the band, so about half of each link's packets."; }
  static std::string card(const Card &c) { return "The " + c.name + " listens at " + c.band + "."; }
  std::string adapter_words(uint64_t dropped) const; // the listening adapter's in the Signal tab
  void log(double t);                                // the links, to stderr

private:
  int _mine_was = -1; // the link the binding phrase gave last (a new one is put on the picture)
};

} // namespace fpv
