// SPDX-License-Identifier: GPL-2.0-only
// The digital viewer: H.265 video (h265.h) in the same window, with the same menu and figures, in place of an analog
// channel. So far from a socket that something else feeds (--video-in); no radio is touched.
#pragma once
#include <atomic>
#include <string>

#include "settings.h"

namespace fpv {

// Until the window is closed, stop, or `seconds` (0: no limit); the program's exit code
int run_digital(Settings &s, const std::string &video_in, bool fullscreen, double seconds, const std::string &log, std::atomic<bool> &stop);

} // namespace fpv
