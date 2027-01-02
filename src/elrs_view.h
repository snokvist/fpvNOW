// SPDX-License-Identifier: GPL-2.0-only
// What both viewers show of ExpressLRS: the links heard (the menu's ELRS tab), and the picked one's figures and sticks
// over the picture (the Ground OSD).
#pragma once
#include <map>
#include <string>

#include "card.h"
#include "elrs_links.h"
#include "record_on_arm.h"
#include "settings.h"
#include "stick_line.h"
#include "stick_nav.h"
#include "uart_sticks.h"
#include "window.h"

namespace fpv {

// How long a link's quad has been armed, "2:34"; it goes on while the link is lost: the quad may still fly. Then how long it was. One that
// was armed when it was first heard, or again after a minute of silence: not known, so nothing
struct Flight {
  bool stood = false, flies = false; // it was heard disarmed; its arming was
  double since = 0, was = -1;        // (boot_s); the last flight's length, s
  double heard = 0;                  // its arm switch, last (boot_s)
  void note(const ElrsLink &l, double now);
  std::string text(double now) const;
};
struct Air : StickNav { // what was heard over the air, longer there than an ElrsView
  std::map<int, Flight> flights; // by the link's id
  RecordOnArm recording;
};

class ElrsView {
public:
  ElrsView(UartSticks &uart, Air &air) : _air(air), _uart(uart) {}
  ElrsLinks links; // (an Adapter's listen_elrs() feeds it)
  StickLine line;  // the picked link's sticks (a real quad's; the simulator has its own). None while its flight controller says another mode than acro
  static std::string not_acro(std::string mode); // ElrsLink::mode's word where it is another flight mode than acro, else ""
  // Each overlay. listens: which adapter does, in the tab's words (rx2(), card()); "": none
  static std::string deaf(const Settings &s); // the one on ELRS does not listen; "Off": none is
  void show(Overlay &o, Settings &s, const std::string &listens);
  static std::string rx2() { return "Listening to the whole band."; }
  static std::string card(const Card &c) { return "Listening to " + c.band + "."; }
  std::string adapter_words(uint64_t dropped) const; // the listening adapter's in the Signal tab
  void log(double t);                                // the links, to stderr

private:
  double _line_at = -1; // (ElrsLink::sticks_at of the last in `line`)
  Air &_air;
  UartSticks &_uart;
  double _looked = 0; // (steady_s) when for serial ports last
  bool _ports = false;
};

} // namespace fpv
