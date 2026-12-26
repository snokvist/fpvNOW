// SPDX-License-Identifier: GPL-2.0-only
// The logo. Beside a notice over the picture: the prop, always turning (spinning_prop). In the menu: the prop, which comes
// up behind the menu's rail as it opens, and the chosen tab's mark: a pill, and in its left end a blade of a great prop
// beside the rail, which pushes the tab's words aside. They move when the menu opens and when another tab is chosen,
// together, and are otherwise still.
#pragma once
#include <array>

#include "painter.h"

namespace fpv {

// The whole prop in a square of px pixels, turning evenly, clockwise as in the menu
void spinning_prop(Painter &p, float x, float y, int px, double now);

class PropWash {
public:
  void opened(double now, int tab); // the menu opens on a tab: the prop comes up and spins down, the blade comes in
  // Another tab: a flick of the prop; the mark goes there and its prop turns on by a blade. other_tabs: not in the same list
  void chosen(double now, int tab, bool other_tabs);
  bool moving(double now) const { return now >= _from && now < _until; }
  // Both in window pixels, dp: a dp in them. The prop in a square of kPropDp, its foot to be drawn over by the rail
  void prop(Painter &p, float x, float y, float dp, double now) const;
  // The mark, to be drawn before the words. x, y, w, h: the first tab's row; step: from one row to the next
  void mark(Painter &p, float x, float y, float w, float h, float step, double now) const;
  float pushed(int tab, double now) const; // how far a tab's words are aside: 0, or 1 (a little over on the way) with the blade there
  static constexpr float kPropDp = 66.5f;

private:
  double flick(double now) const; // degrees still to go
  double swing(double now) const; // seconds since the blade set off
  double turn(double now) const;  // degrees the blade has still to go
  float row(double now) const;    // where the mark is
  double _from = 0, _until = 0, _opened = -10, _flicked = -10, _flick = 0;
  int _tab = 0;
  double _swung = -10, _swung_least = 0, _turn = 0;
  float _row = 0;                    // these two: as the last change began, so that a quick next one goes on from there
  std::array<float, 8> _pushed = {}; // (more than there are tabs)
};

} // namespace fpv
