// SPDX-License-Identifier: GPL-2.0-only
// The analog viewer: the 8812BUs (and a MediaTek card in SDR mode) on an analog transmitter, their fields merged; one of
// them can listen for an ExpressLRS link instead.
#pragma once
#include <atomic>
#include <functional>
#include <string>
#include <vector>

#include "settings.h"
#include "uart_sticks.h"
#include "window.h"

namespace fpv {

struct Air; // (elrs_view.h)

class Card;
class Recorder;
class Sound;

struct AnalogOptions {
  double mhz = 0;                  // watched at first (0: the settings' channel)
  int adapters = 2;                // 8812BUs at most
  bool scan = false;               // start with a scan
  std::vector<std::string> replay; // recordings in place of the adapters
  bool sim = false;                // `card` is a simulator (sim_card.h): it alone, always on the picture, whatever the settings say of a card
  // ... whose menu's Radio may name an adapter on USB or the computer's own card (own; null: none): that listens to ExpressLRS, and each packet's
  // channels go to sticks, from its thread
  Card *own = nullptr;
  std::function<void(const RcChannels &)> sticks;
};

// air: what the sticks heard over the air were last known to do, kept over a switch (as uart keeps its own).
// Until the window is closed, stop, `seconds` (0: no limit), or the menu's switch to digital. "", or why it could not run
std::string run_analog(Window &win, Settings &s, Sound &sound, Recorder &recorder, Card *card, UartSticks &uart, Air &air, const AnalogOptions &o, double seconds, const std::string &log, std::atomic<bool> &stop);

} // namespace fpv
