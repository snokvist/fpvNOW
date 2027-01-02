// SPDX-License-Identifier: GPL-2.0-only
// Draws the stick line (stick_line.h) over the picture, in the HUD's orange with a black outline.
#pragma once
#include <GLES3/gl3.h>

#include <utility>
#include <vector>

#include "stick_line.h"

namespace fpv {

class StickLinePainter {
public:
  StickLinePainter();
  ~StickLinePainter();
  StickLinePainter(const StickLinePainter &) = delete;
  StickLinePainter &operator=(const StickLinePainter &) = delete;
  // Over the picture at (x, y, w, h) of a window `high` pixels high, from its top; none of it beside the picture
  void draw(const std::vector<StickLine::Head> &heads, int x, int y, int w, int h, int high);
  static std::pair<int, int> rows(const std::vector<StickLine::Head> &heads, int y, int w, int h); // the window's rows it is in, from .. to; none: 0, 0

private:
  GLuint _prog = 0, _vao = 0;
  GLint _size = -1, _at = -1, _tip = -1, _look = -1;
};

} // namespace fpv
