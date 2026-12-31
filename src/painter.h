// SPDX-License-Identifier: GPL-2.0-only
// Text and shapes over the picture, in window pixels (top left 0, 0), with OpenGL ES 3: the system's sans-serif
// (fontconfig; Noto Sans here, near fpvDROID's Android sans-serif) baked by FreeType, an atlas for each size as it is
// first asked for; rounded rectangles, outlines and discs drawn exactly in the shader (a rounded box's distance), so
// that fpvDROID's controls come out as on the phone. Everything since the last draw() goes up in submission order.
#pragma once
#include <GLES3/gl3.h>

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace fpv {

struct Rgba {
  float r, g, b, a;
  bool operator==(const Rgba &) const = default;
};

// fpvDROID's skin (android/.../Widgets.kt, Skin)
namespace skin {
constexpr Rgba kText{1, 1, 1, 242 / 255.f};
constexpr Rgba kText2{1, 1, 1, 194 / 255.f}; // what explains
constexpr Rgba kText3{1, 1, 1, 150 / 255.f}; // what merely labels
constexpr Rgba kFill{1, 1, 1, 22 / 255.f};
constexpr Rgba kFillStrong{1, 1, 1, 40 / 255.f};
constexpr Rgba kStroke{1, 1, 1, 30 / 255.f};
constexpr Rgba kPanel{20 / 255.f, 22 / 255.f, 26 / 255.f, 1};
constexpr Rgba kOnLight{16 / 255.f, 18 / 255.f, 22 / 255.f, 1}; // text on a white control
constexpr Rgba kWhite{1, 1, 1, 238 / 255.f};                    // a white control
constexpr Rgba kAccent{61 / 255.f, 220 / 255.f, 180 / 255.f, 1}; // a good signal, and nothing else
constexpr Rgba kOrange{1, 90 / 255.f, 31 / 255.f, 1};             // the logo's
constexpr Rgba kBurnt{184 / 255.f, 70 / 255.f, 26 / 255.f, 1};   // what is on or chosen: the logo's orange, darker (white on it: 5 to 1)
constexpr Rgba kWarn{1, 182 / 255.f, 72 / 255.f, 1};
constexpr Rgba kRecord{214 / 255.f, 48 / 255.f, 49 / 255.f, 1};
constexpr Rgba kError{1, 112 / 255.f, 112 / 255.f, 1};
} // namespace skin

GLuint compile_shader(GLenum kind, const char *src); // (throws with its log)
GLuint link_program(const char *vs, const char *fs); // the two compiled and linked (throws with its log)

class Painter {
public:
  Painter();
  ~Painter();
  // Edge: the bold letters' silhouette, grown by their outline; to be drawn under them
  enum class Face { Regular, Bold, Edge };
  // Text px high (em). Baseline at y. Returns the x after it.
  float text(float x, float y, const std::string &utf8, int px, Rgba c, Face face = Face::Regular);
  float width(const std::string &utf8, int px, Face face = Face::Regular);
  std::vector<std::string> wrap(const std::string &utf8, int px, float width, Face face = Face::Regular); // its lines, none wider
  // A rounded rectangle filled (r: its corners' radius; h / 2 for a pill, w / 2 = h / 2 for a disc), or its outline
  void rect(float x, float y, float w, float h, Rgba c, float r = 0);
  void outline(float x, float y, float w, float h, Rgba c, float r, float line = 1);
  void line(float x0, float y0, float x1, float y1, float wide, Rgba c); // a straight one, any way
  // A drawing in one colour: an SVG's path (M, L, C and Z, absolute, even-odd) in a square of `box`, filled in one of px
  // pixels. Made once, and anew when a name comes in another size
  struct Mask {
    GLuint tex = 0;
    int px = 0;
  };
  Mask drawing(const std::string &name, const char *path, int px, float box);
  // ... its top left at x, y, turned about its middle (radians, clockwise); of it only what is inside a rounded rectangle
  struct Rounded {
    float x, y, w, h, r;
  };
  void mask(const Mask &m, float x, float y, Rgba c, float turn = 0, const Rounded *inside = nullptr);
  void draw(int w, int h); // everything since the last draw, then cleared

private:
  struct Glyph {
    float u0 = 0, v0 = 0, u1 = 0, v1 = 0;
    int w = 0, h = 0, left = 0, top = 0;
    float advance = 0;
  };
  struct Font {
    GLuint tex = 0;
    std::vector<Glyph> g; // code points 0..255 (Latin-1)
  };
  Font &font(int px, Face face);
  void bake(Font &f, int px, Face face);
  void shape(float x, float y, float w, float h, Rgba c, float r, float line, float ux = 1, float uy = 0); // ux, uy: where its width points, turned about its middle
  void push(GLuint tex, const float *v, size_t floats);

  struct File {
    std::string name;
    int index = 0;
    bool embolden = false; // (no bold one there: made so)
  };
  static File sans_serif(bool bold), system_sans_serif(bool bold);

  File _regular, _bold;
  std::map<std::pair<int, Face>, std::unique_ptr<Font>> _fonts;
  std::map<std::string, Mask> _masks;
  GLuint _prog = 0, _vao = 0, _vbo = 0, _none = 0;
  GLint _u_size = -1;
  struct Run {
    GLuint tex;
    size_t first, count; // vertices
  };
  std::vector<Run> _runs;
  std::vector<float> _v; // per vertex: x y | u v | r g b a | local x y | half w, half h, radius, line (a glyph, a drawing: radius -1, line: its frame's radius or 0)
};

} // namespace fpv
