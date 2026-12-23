// SPDX-License-Identifier: GPL-2.0-only
// The digital viewer: H.265 video (h265.h) in the same window, with the same menu and figures, in place of an analog
// channel: a waybeam-now camera's, over its link (link_process.h), or from a socket that something else feeds.
#pragma once
#include <atomic>
#include <string>

#include "settings.h"

namespace fpv {

// The camera: s.camera_id on s.camera_channel; or, with video_in, that socket and no radio. menu_tab: the menu open on it
// (-1: closed). Until the window is closed, stop, or `seconds` (0: no limit); the program's exit code
int run_digital(Settings &s, const std::string &video_in, bool fullscreen, int menu_tab, double seconds, const std::string &log, std::atomic<bool> &stop);

} // namespace fpv
