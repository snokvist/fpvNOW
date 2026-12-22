// SPDX-License-Identifier: GPL-2.0-only
// Text and filled rectangles over the picture, in window pixels (top left 0, 0), with OpenGL ES 3: the system's
// sans-serif (fontconfig; Noto Sans here, near fpvDROID's Android sans-serif) baked by FreeType into one atlas at two
// sizes, and every shape drawn in one call a frame.
#pragma once
#include <GLES3/gl3.h>

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace fpv {

struct Rgba {
  float r, g, b, a;
};

// fpvDROID's skin (android/.../Widgets.kt, Skin)
namespace skin {
constexpr Rgba kText{1, 1, 1, 242 / 255.f};
constexpr Rgba kText2{1, 1, 1, 194 / 255.f}; // what explains
constexpr Rgba kText3{1, 1, 1, 150 / 255.f}; // what merely labels
constexpr Rgba kAccent{61 / 255.f, 220 / 255.f, 180 / 255.f, 1};
constexpr Rgba kWarn{1, 182 / 255.f, 72 / 255.f, 1};
constexpr Rgba kError{1, 112 / 255.f, 112 / 255.f, 1};
constexpr Rgba kPanel{20 / 255.f, 22 / 255.f, 26 / 255.f, 1};
} // namespace skin

class Painter {
public:
  enum Size { Small, Normal, kSizes };
  Painter();
  ~Painter();
  // Text sizes for a window this high (re-bakes the atlas when they change)
  void fit(int height);
  int px(Size s) const { return _px[s]; } // the size's pixel height (em)
  float width(const std::string &utf8, Size s, float spacing = 0) const;
  // Text with its baseline at y; spacing: extra pixels after each letter. Returns the x after it.
  float text(float x, float y, const std::string &utf8, Size s, Rgba c, float spacing = 0);
  void rect(float x, float y, float w, float h, Rgba c);
  void draw(int w, int h); // everything since the last draw, then cleared

private:
  struct Glyph {
    float u0, v0, u1, v1;
    int w = 0, h = 0, left = 0, top = 0;
    float advance = 0;
  };
  void bake();
  const Glyph *glyph(uint32_t cp, Size s) const;
  void quad(float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1, Rgba c);

  std::string _font;
  int _px[kSizes] = {0, 0};
  std::array<std::vector<Glyph>, kSizes> _g; // code points 0..255 (Latin-1)
  float _white_u = 0, _white_v = 0;
  GLuint _tex = 0, _prog = 0, _vao = 0, _vbo = 0;
  GLint _u_size = -1;
  std::vector<float> _v; // x y u v r g b a
};

} // namespace fpv
