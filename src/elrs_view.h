// SPDX-License-Identifier: GPL-2.0-only
// What both viewers show of ExpressLRS: the links heard (the menu's ELRS tab), and the picked one's figures and sticks
// over the picture (the Ground OSD).
#pragma once
#include <string>

#include "card.h"
#include "elrs_links.h"
#include "settings.h"
#include "stick_nav.h"
#include "uart_sticks.h"
#include "window.h"

namespace fpv {

class ElrsView {
public:
  ElrsView(UartSticks &uart, StickNav &air) : _sticks(air), _uart(uart) {} // (air: the sticks heard over the air, longer there than this)
  ElrsLinks links; // (an Adapter's listen_elrs() feeds it)
  // Each overlay. listens: which adapter does, in the tab's words (rx2(), card()); "": none
  static std::string deaf(const Settings &s); // the one on ELRS does not listen; "Off": none is
  void show(Overlay &o, Settings &s, const std::string &listens);
  static std::string rx2() { return "Listening to the whole band."; }
  static std::string card(const Card &c) { return "Listening to " + c.band + "."; }
  std::string adapter_words(uint64_t dropped) const; // the listening adapter's in the Signal tab
  void log(double t);                                // the links, to stderr

private:
  StickNav &_sticks;
  UartSticks &_uart;
  double _looked = 0; // (steady_s) when for serial ports last
  bool _ports = false;
  int _mine_was = -1; // the link the binding phrase gave last (a new one is put on the picture)
  std::string _phrase_was; // (another one typed in Sim: a link picked before it flies no more)
};

} // namespace fpv
