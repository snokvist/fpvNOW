// SPDX-License-Identifier: GPL-2.0-only
// The figures over the picture as OSD characters, as the HDZero goggles draw a flight controller's: fpvDROID's OSD
// painter (third_party/fpvdroid-osd) with the goggles' Betaflight font, on their 50 x 18 grid over the screen's 16:9
// middle (the goggles' screen, whatever the picture's shape). The receiver's figures up the bottom corners (the channel's
// left, the link's right), the Ground OSD (the ExpressLRS link's) down the top right. The font has capitals only; a
// figure at level 2 (red elsewhere) blinks, as Betaflight's warnings do. An HDZero decoder would hand its VTX's grid
// (hdz::Osd, from its data link) to the same painter.
#pragma once
#include <string>

#include "../third_party/fpvdroid-osd/osd_draw.h"
#include "window.h"

namespace fpv::osd {

// Betaflight's symbols in the font, for a figure's text
inline const std::string kRssi = "\x01", kVolt = "\x06", kLq = "\x7b";
std::string battery(int percent); // its gauge, full to empty (green to red); percent <= 0: the plain battery

// The overlay's figures on the grid at moment t (s: the blinking)
hdz::Osd grid(const Overlay &ov, double t);
// The painter, with the font (built into fpvnow)
const kp::OsdPainter &painter();

} // namespace fpv::osd
