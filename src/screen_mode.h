// SPDX-License-Identifier: GPL-2.0-only
#pragma once

namespace fpv {

struct ScreenMode {
  int w, h;
  double hz;
  bool now; // the one that is on
};

} // namespace fpv
