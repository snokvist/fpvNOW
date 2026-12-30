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
  // How long the shown link's quad has been armed, "2:34"; it goes on while the link is lost: the quad may still fly. Then how long it
  // was. One that was armed when it was first heard: not known, so nothing
  struct Flight {
    int id = -1;
    bool stood = false, flies = false; // it was heard disarmed; its arming was
    double since = 0, was = -1;        // (steady_s); the last flight's length, s
  } _flight;
  std::string flight(const ElrsLink &l);
};

} // namespace fpv
