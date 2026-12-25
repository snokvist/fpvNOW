// SPDX-License-Identifier: GPL-2.0-only
// The logo in the menu, and only there: the prop, which comes up behind the menu's rail as it opens, and the stroke of
// paint behind the chosen tab. They move when the menu opens and when another tab is chosen, together, and are
// otherwise still.
#pragma once
#include "painter.h"

namespace fpv {

class PropWash {
public:
  void opened(double now); // the menu opens: the prop comes up and spins down, the tab is painted
  void chosen(double now); // another tab: a flick of the prop, which throws the paint
  bool moving(double now) const { return now >= _from && now < _until; }
  // Both in window pixels, dp: a dp in them. The prop in a square of kPropDp, its foot to be drawn over by the rail
  void prop(Painter &p, float x, float y, float dp, double now) const;
  // The stroke over a tab's row (as high as it), as long as its words need, which end at text_end
  void stroke(Painter &p, float x, float y, float w, float h, float text_end, int tab, double now) const;
  static constexpr float kPropDp = 66.5f;

private:
  double flick(double now) const; // degrees still to go
  double _from = 0, _until = 0, _opened = -10, _painted = -10, _flicked = -10, _flick = 0;
};

} // namespace fpv
