// SPDX-License-Identifier: GPL-2.0-only
// The HUD: the figures on two panels in the screen's bottom corners instead of as OSD characters (osd.h); after fpvOS's
// canopy HUD, in the logo's orange, drawn by code of our own. Each panel is hinged at its edge of the screen and turned
// away from the viewer: in true perspective, largest at the edge, its figures a little in front of its ground. The quad's on the
// left (the ExpressLRS link's), the video's on the right (Overlay::quad, video). What is badly off
// is white on a red block: its shape says so, not the red beside the orange. The panels lean with the sticks (hud_motion.h).
#pragma once
#include <GLES3/gl3.h>

#include <array>
#include <string>
#include <vector>

#include "hud_motion.h"
#include "painter.h" // Rgba, link_program
#include "window.h"

namespace fpv {

class Hud {
public:
  Hud();
  ~Hud();
  Hud(const Hud &) = delete;
  Hud &operator=(const Hud &) = delete;
  // Over a window w x h at time t (steady, s). (The vertices are made anew only when a figure or the window changes)
  void draw(const Overlay &ov, int w, int h, double t);
  bool lean(const Overlay &ov, double t); // before draw(): the panels go with the sticks; true: they have moved
  int rows(int w, int h) const;           // how far up from the window's foot they reach, however they lean
  bool moving() const { return _motion.moving(); } // it has to be drawn again for the panels to come to rest

private:
  enum Weight { Medium, SemiBold };
  struct Glyph {
    float u0 = 0, v0 = 0, u1 = 0, v1 = 0;
    float w = 0, h = 0, left = 0, top = 0, advance = 0; // units
  };
  struct Font {
    int size = 0; // units
    Weight weight = Medium;
    std::vector<Glyph> g; // Latin-1
    float digit = 0;      // the widest digit's advance: every digit's, so that nothing moves as numbers change
  };
  using Mat = std::array<float, 16>;

  void bake(float scale);
  const Font &font(int size, Weight w) const;
  float advance(const Font &f, unsigned cp) const;
  float width(const std::string &s, int size, Weight w) const;
  // (in units; side: 1 the left panel, -1 the right one, whose x go from 0 at the edge down)
  float text(float x, float y, const std::string &s, int size, Weight w, Rgba c, float shrink = 1);
  float figure(float x, float y, const Figure &f, int size, Weight w, Rgba c, float shrink = 1); // by its level; x: its left
  void box(float x, float y, float w, float h, Rgba from, Rgba to, float slant = 0); // from: its left's
  void box(float x, float y, float w, float h, Rgba c, float slant = 0) { box(x, y, w, h, c, c, slant); }
  void bar(const HudPanel::Bar &b, float y, float h, int n, Rgba c, int side);
  void panel(const HudPanel &p, int side);
  void quad(const float (&at)[4][2], const float (&local)[4][2], const Rgba (&c)[4], float hw, float hh, float kind);
  Mat wing(int side, float w, float h) const; // a panel's units to the screen, as it leans now

  HudMotion _motion;
  GLuint _prog = 0, _vao = 0, _vbo = 0, _tex = 0;
  GLint _u_at = -1;
  std::vector<Font> _fonts;
  std::vector<float> _v; // per vertex: x y z | u v, or the place in the shape | r g b a | half w, half h, kind
  struct Part {
    int first = 0, count = 0;
  };
  std::array<Part, 2> _parts; // left, right
  float _z = 0;               // the layer being made
  // what the vertices are of
  HudPanel _quad, _video;
  int _w = 0, _h = 0;
  float _scale = 0; // the atlas's
};

} // namespace fpv
