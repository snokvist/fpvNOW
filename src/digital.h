// SPDX-License-Identifier: GPL-2.0-only
// The digital viewer: H.265 video (h265.h) in the same window, with the same menu and figures, in place of an analog
// channel: a waybeam-now camera's, over its link (link_process.h), or from a socket that something else feeds.
#pragma once
#include <atomic>
#include <string>

#include "settings.h"
#include "uart_sticks.h"
#include "window.h"

namespace fpv {

struct Air; // (elrs_view.h)

class Card;
class Recorder;
class Sound;

// The camera the settings have, on up to `adapters` USB adapters (the second, an 8812BU, or the computer's own card, can listen for ExpressLRS), or on that card with none plugged in; or, with video_in, that socket and no radio. Until the window
// is closed, stop, `seconds` (0: no limit), or the menu's switch to analog. "", or why it could not run. sound: on while it runs. air: as run_analog's
std::string run_digital(Window &win, Settings &s, Sound &sound, Recorder &recorder, Card *card, UartSticks &uart, Air &air, const std::string &video_in, int adapters, double seconds, const std::string &log, std::atomic<bool> &stop);

} // namespace fpv
