// SPDX-License-Identifier: GPL-2.0-only
#include "hud.h"

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_GLYPH_H
#include FT_STROKER_H

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <stdexcept>

// The fonts, built in (CMakeLists.txt: FPVNOW_HUD_FONTS, their folder)
#define FONT(name, file)                                                                                                       \
  asm(".section .rodata\n.balign 4\n.globl " #name "\n.hidden " #name "\n.globl " #name "_end\n.hidden " #name "_end\n" #name ":\n" \
      ".incbin \"" FPVNOW_HUD_FONTS "/" file "\"\n" #name "_end:\n.previous\n");                                                  \
  extern "C" const unsigned char name[], name##_end[];
FONT(fpvnow_hud_medium, "ChakraPetch-Medium.ttf")
FONT(fpvnow_hud_semibold, "ChakraPetch-SemiBold.ttf")
#undef FONT

namespace fpv {

namespace {

constexpr int kFloats = 12; // a vertex
constexpr float kPi = 3.14159265f;

// The panels, in units of 1/720 of the screen's height: y down from its foot, x in from its edge
constexpr float kTurn = 27 * kPi / 180;  // away from the viewer
constexpr float kEye = 820;              // the viewer's distance
constexpr float kBehind = 26;            // the ground, behind the figures
constexpr float kIn = 28, kOut = 304;    // the figures, from .. to
constexpr float kShoulder = 334, kTip = 424; // the ground narrows from .. to; its lines end where it begins to
constexpr float kBleed = 110;            // it goes on past the edge, which leaning would show else
constexpr float kFoot = -6, kRow = 22;
constexpr float kLeast = 1080;           // a window narrower than this many units: all of it smaller

constexpr unsigned kFigureSpace = 0xa0; // (Latin-1's no-break space: as wide as a digit)

constexpr Rgba rgb(unsigned hex, float a = 1) { return {static_cast<float>(hex >> 16 & 255) / 255, static_cast<float>(hex >> 8 & 255) / 255, static_cast<float>(hex & 255) / 255, a}; }
constexpr Rgba kText = rgb(0xfff5ea), kQuiet = rgb(0xd9c4b2), kData = rgb(0xff8a3c), kDim = rgb(0x5a3a28, 0.6f), kFair = rgb(0xffe23a), kBad = rgb(0xe0182d);
constexpr Rgba kLive = skin::kOrange; // the logo's
constexpr unsigned kGround = 0x160b06;

// The next character of UTF-8 text, Latin-1 (else '?')
unsigned next_cp(const std::string &s, size_t &i) {
  const auto c = static_cast<unsigned char>(s[i++]);
  if (c < 0x80)
    return c;
  if ((c & 0xfc) == 0xc0 && i < s.size())
    return ((c & 3u) << 6) | (static_cast<unsigned char>(s[i++]) & 0x3fu);
  while (i < s.size() && (static_cast<unsigned char>(s[i]) & 0xc0) == 0x80)
    i++;
  return '?';
}

} // namespace

Hud::Hud() {
  // (kind 0) a glyph: its coverage and its outline's from the atlas; (1) a box, slanted or not, by the place in it; (2) the ground: a
  // box that narrows to a point, clearer towards it; (3) a disc. Edges are smoothed over a pixel by how fast the place goes past there
  const char *vs = "#version 300 es\n"
                   "layout(location = 0) in vec3 pos; layout(location = 1) in vec2 uv; layout(location = 2) in vec4 col; layout(location = 3) in vec3 shape;\n"
                   "uniform mat4 at; out vec2 l; out vec4 c; out vec3 s;\n"
                   "void main() { l = uv; c = col; s = shape; gl_Position = at * vec4(pos, 1.0); }\n";
  const char *fs = "#version 300 es\n"
                   "precision highp float;\n"
                   "in vec2 l; in vec4 c; in vec3 s; uniform sampler2D atlas; out vec4 o;\n"
                   "float edge(float d) { return clamp(0.5 + d / max(length(vec2(dFdx(d), dFdy(d))), 1e-5), 0.0, 1.0); }\n"
                   "void main() {\n"
                   "  vec4 k = clamp(c, 0.0, 1.0);\n"
                   "  vec2 g = texture(atlas, l).rg;\n"
                   "  float x = edge(s.x - abs(l.x)), y = edge(s.y * (s.z > 1.5 ? min(1.0, (424.0 - l.x) / 90.0) : 1.0) - abs(l.y));\n"
                   "  if (s.z < 0.5) {\n"
                   "    float under = g.g * 0.55 * (1.0 - g.r), a = g.r + under;\n"
                   "    o = vec4(mix(vec3(0.086, 0.043, 0.024), k.rgb, g.r / max(a, 1e-3)), k.a * a);\n"
                   "  } else if (s.z > 2.5) o = vec4(k.rgb, k.a * edge(s.x - length(l)));\n"
                   "  else if (s.z < 1.5) o = vec4(k.rgb, k.a * x * y);\n"
                   "  else o = vec4(k.rgb, min(k.a, clamp(1.45 * (424.0 - l.x) / 424.0, 0.0, 1.0)) * y);\n"
                   "}\n";
  static_assert(kTip == 424 && kTip - kShoulder == 90); // (as in the shader)
  _prog = link_program(vs, fs);
  _u_at = glGetUniformLocation(_prog, "at");
  glGenVertexArrays(1, &_vao);
  glGenBuffers(1, &_vbo);
  glBindVertexArray(_vao);
  glBindBuffer(GL_ARRAY_BUFFER, _vbo);
  size_t off = 0;
  const int sizes[4] = {3, 2, 4, 3};
  for (GLuint a = 0; a < 4; a++) {
    glEnableVertexAttribArray(a);
    glVertexAttribPointer(a, sizes[a], GL_FLOAT, GL_FALSE, kFloats * sizeof(float), reinterpret_cast<void *>(off * sizeof(float)));
    off += static_cast<size_t>(sizes[a]);
  }
  glBindVertexArray(0);
  glGenTextures(1, &_tex);
  glBindTexture(GL_TEXTURE_2D, _tex);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}

Hud::~Hud() {
  glDeleteTextures(1, &_tex);
  glDeleteBuffers(1, &_vbo);
  glDeleteVertexArrays(1, &_vao);
  glDeleteProgram(_prog);
}

// Every size the HUD writes in, for a screen of `scale` pixels a unit: each glyph and its outline (red, green)
void Hud::bake(float scale) {
  _fonts.clear();
  FT_Library lib;
  if (FT_Init_FreeType(&lib))
    throw std::runtime_error("FreeType does not start");
  constexpr int kW = 2048;
  std::vector<uint8_t> atlas;
  int x = 1, y = 1, shelf = 0;
  struct At {
    int x, y;
  };
  std::vector<std::vector<At>> places;
  for (const auto &[size, weight] : {std::pair(52, SemiBold), std::pair(26, Medium), std::pair(24, SemiBold), std::pair(22, Medium), std::pair(19, Medium), std::pair(17, Medium)}) {
    Font &f = _fonts.emplace_back();
    f.size = size, f.weight = weight, f.g.assign(256, {});
    std::vector<At> &at = places.emplace_back(256, At{0, 0});
    const unsigned char *data = weight == Medium ? fpvnow_hud_medium : fpvnow_hud_semibold, *end = weight == Medium ? fpvnow_hud_medium_end : fpvnow_hud_semibold_end;
    FT_Face face;
    if (FT_New_Memory_Face(lib, data, end - data, 0, &face))
      throw std::runtime_error("the HUD's font does not read");
    const float px = static_cast<float>(size) * scale;
    FT_Set_Char_Size(face, 0, std::lround(px * 64), 72, 72);
    FT_Stroker grow = nullptr;
    if (FT_Stroker_New(lib, &grow))
      throw std::runtime_error("FreeType makes no outlines");
    FT_Stroker_Set(grow, std::max(48L, std::lround(px * 64 * 0.06f)), FT_STROKER_LINECAP_ROUND, FT_STROKER_LINEJOIN_ROUND, 0);
    for (unsigned cp = 32; cp < 256; cp++) {
      if ((cp >= 127 && cp <= 160) || FT_Load_Char(face, cp, FT_LOAD_NO_HINTING | FT_LOAD_NO_BITMAP))
        continue;
      Glyph &g = f.g[cp];
      g.advance = static_cast<float>(face->glyph->linearHoriAdvance) / 65536.f / scale;
      FT_Glyph fill, edge;
      if (FT_Get_Glyph(face->glyph, &fill))
        continue;
      FT_Glyph_Copy(fill, &edge);
      if (FT_Glyph_StrokeBorder(&edge, grow, false, true) || FT_Glyph_To_Bitmap(&edge, FT_RENDER_MODE_NORMAL, nullptr, true) ||
          FT_Glyph_To_Bitmap(&fill, FT_RENDER_MODE_NORMAL, nullptr, true)) {
        FT_Done_Glyph(fill), FT_Done_Glyph(edge);
        continue;
      }
      const auto *a = reinterpret_cast<FT_BitmapGlyph>(fill), *b = reinterpret_cast<FT_BitmapGlyph>(edge);
      // (a pixel of nothing around both, for the smoothing between texels)
      const int left = std::min(a->left, b->left) - 1, top = std::max(a->top, b->top) + 1;
      const int right = std::max(a->left + static_cast<int>(a->bitmap.width), b->left + static_cast<int>(b->bitmap.width)) + 1;
      const int foot = std::min(a->top - static_cast<int>(a->bitmap.rows), b->top - static_cast<int>(b->bitmap.rows)) - 1;
      const int w = right - left, h = top - foot;
      if (b->bitmap.width > 0) {
        if (x + w + 1 > kW)
          x = 1, y += shelf + 1, shelf = 0;
        shelf = std::max(shelf, h);
        atlas.resize(static_cast<size_t>(kW) * 2 * static_cast<size_t>(y + shelf + 1), 0);
        const auto put = [&](const FT_BitmapGlyphRec_ *m, int channel) {
          for (int r = 0; r < static_cast<int>(m->bitmap.rows); r++)
            for (int c = 0; c < static_cast<int>(m->bitmap.width); c++)
              atlas[(static_cast<size_t>(y + top - m->top + r) * kW + static_cast<size_t>(x + m->left - left + c)) * 2 + static_cast<size_t>(channel)] = m->bitmap.buffer[r * m->bitmap.pitch + c];
        };
        put(a, 0), put(b, 1);
        g.w = static_cast<float>(w) / scale, g.h = static_cast<float>(h) / scale, g.left = static_cast<float>(left) / scale, g.top = static_cast<float>(top) / scale;
        at[cp] = {x, y};
        x += w + 1;
      }
      FT_Done_Glyph(fill), FT_Done_Glyph(edge);
    }
    for (unsigned d = '0'; d <= '9'; d++)
      f.digit = std::max(f.digit, f.g[d].advance);
    FT_Stroker_Done(grow);
    FT_Done_Face(face);
  }
  FT_Done_FreeType(lib);
  const int rows = static_cast<int>(atlas.size() / (kW * 2));
  for (size_t i = 0; i < _fonts.size(); i++)
    for (size_t cp = 0; cp < 256; cp++) {
      Glyph &g = _fonts[i].g[cp];
      const At p = places[i][cp];
      g.u0 = static_cast<float>(p.x) / kW, g.v0 = static_cast<float>(p.y) / static_cast<float>(rows);
      g.u1 = g.u0 + g.w * scale / kW, g.v1 = g.v0 + g.h * scale / static_cast<float>(rows);
    }
  glBindTexture(GL_TEXTURE_2D, _tex);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RG8, kW, rows, 0, GL_RG, GL_UNSIGNED_BYTE, atlas.data());
  glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
}

const Hud::Font &Hud::font(int size, Weight w) const {
  for (const Font &f : _fonts)
    if (f.size == size && f.weight == w)
      return f;
  throw std::logic_error("the HUD has no such font"); // (bake's list)
}

float Hud::advance(const Font &f, unsigned cp) const { return (cp >= '0' && cp <= '9') || cp == kFigureSpace ? f.digit : f.g[cp].advance; }

float Hud::width(const std::string &s, int size, Weight w) const {
  const Font &f = font(size, w);
  float x = 0;
  for (size_t i = 0; i < s.size();)
    x += advance(f, next_cp(s, i));
  return x;
}

void Hud::quad(const float (&at)[4][2], const float (&local)[4][2], const Rgba (&c)[4], float hw, float hh, float kind) {
  for (const int k : {0, 1, 2, 1, 3, 2})
    _v.insert(_v.end(), {at[k][0], at[k][1], _z, local[k][0], local[k][1], c[k].r, c[k].g, c[k].b, c[k].a, hw, hh, kind});
}

float Hud::text(float x, float y, const std::string &s, int size, Weight w, Rgba c, float shrink) {
  const Font &f = font(size, w);
  for (size_t i = 0; i < s.size();) {
    const unsigned cp = next_cp(s, i);
    const Glyph &g = f.g[cp];
    const float wide = advance(f, cp);
    if (g.w > 0) {
      const float x0 = x + (g.left + (wide - g.advance) / 2) * shrink, x1 = x0 + g.w * shrink, y0 = y - g.top * shrink, y1 = y0 + g.h * shrink;
      quad({{x0, y0}, {x1, y0}, {x0, y1}, {x1, y1}}, {{g.u0, g.v0}, {g.u1, g.v0}, {g.u0, g.v1}, {g.u1, g.v1}}, {c, c, c, c}, 0, 0, 0);
    }
    x += wide * shrink;
  }
  return x;
}

// slant: how much further right its top is than its foot
void Hud::box(float x, float y, float w, float h, Rgba from, Rgba to, float slant, float kind) {
  const float hw = w / 2, hh = h / 2, pad = 2; // (round it, for the edge's soft half; the colour goes on as it does inside)
  const auto at = [&](float u, float v) { return x + hw + u - slant * v / h; };
  const auto mix = [&](float u) {
    const float k = (u + hw) / w;
    return Rgba{from.r + (to.r - from.r) * k, from.g + (to.g - from.g) * k, from.b + (to.b - from.b) * k, from.a + (to.a - from.a) * k};
  };
  const float l = -hw - pad, r = hw + pad, t = -hh - pad, b = hh + pad;
  quad({{at(l, t), y + hh + t}, {at(r, t), y + hh + t}, {at(l, b), y + hh + b}, {at(r, b), y + hh + b}}, {{l, t}, {r, t}, {l, b}, {r, b}}, {mix(l), mix(r), mix(l), mix(r)}, hw, hh, kind);
}

namespace {
constexpr float kPad = 6; // beside a figure on its red block
}

float Hud::figure_width(const Figure &f, int size, Weight w) const { return width(f.text, size, w) + (f.level == 2 ? 2 * kPad : 0); }

float Hud::figure(float x, float y, const Figure &f, int size, Weight w, Rgba c, float shrink) {
  if (f.level == 2) {
    const auto s = static_cast<float>(size) * shrink;
    box(x, y - s * 0.84f, figure_width(f, size, w) * shrink, s * 1.02f, kBad);
    return text(x + kPad * shrink, y, f.text, size, w, {1, 1, 1, 1}, shrink) + kPad * shrink;
  }
  return text(x, y, f.text, size, w, f.level == 1 ? kFair : c, shrink);
}

// Along the figures' width in n slanted parts, full from the screen's edge
void Hud::bar(const HudPanel::Bar &b, float y, float h, int n, Rgba c, int side) {
  const float gap = 3, w = (kOut - kIn - gap * static_cast<float>(n - 1)) / static_cast<float>(n);
  const int on = static_cast<int>(std::lround(static_cast<float>(n) * std::clamp(b.full, 0.f, 1.f)));
  for (int i = 0; i < n; i++) {
    const float in = kIn + static_cast<float>(i) * (w + gap);
    box(side > 0 ? in : -in - w, y, w, h, i >= on ? kDim : b.level == 2 ? kBad : b.level == 1 ? kFair : c, h * 0.3f * static_cast<float>(side));
  }
}

// From its foot up: what there is of it
void Hud::panel(const HudPanel &p, int side) {
  if (p.empty())
    return;
  const auto s = static_cast<float>(side);
  const auto from = [&](float in, float w) { return side > 0 ? in : -in - w; }; // the left of what is w wide, `in` from the edge
  // the heights first: the ground is under all the rest
  float y = kFoot - 25;
  const float last = y;
  const size_t rows = p.rows.size();
  y -= kRow * static_cast<float>(rows);
  const float first = last - kRow * static_cast<float>(rows > 0 ? rows - 1 : 0);
  const int bars = (p.bars[0].full >= 0) + (p.bars[1].full >= 0);
  float over = rows ? first - 20 : last; // (the row's capitals)
  const float bar1 = over - 12, bar0 = (p.bars[1].full >= 0 ? bar1 - 5 : over - 5) - 13;
  if (bars)
    over = (p.bars[0].full >= 0 ? bar0 : bar1) - 13;
  else
    over -= p.big.text.empty() ? 16 : 6;
  const float big = over, top = p.big.text.empty() ? over - 6 : big - 63;

  _z = -kBehind;
  { // the ground and its two lines, with a gap for the head
    const float h = kFoot - top, mid = top + h / 2;
    const Rgba a = rgb(kGround, 0.86f), b = rgb(kGround, 0.55f);
    const auto k = [&](float x) { return Rgba{a.r, a.g, a.b, a.a + (b.a - a.a) * x / 260}; };
    const float x0 = -kBleed, x1 = kTip, up = -h / 2 - 2, dn = h / 2 + 2;
    quad({{x0 * s, mid + up}, {x1 * s, mid + up}, {x0 * s, mid + dn}, {x1 * s, mid + dn}}, {{x0, up}, {x1, up}, {x0, dn}, {x1, dn}}, {k(x0), k(x1), k(x0), k(x1)}, 0, h / 2, 2);
    const auto line = [&](float y0, float x, float to) { // (clearer towards the shoulder, over its last half)
      const auto at = [&](float in) { return Rgba{kLive.r, kLive.g, kLive.b, 1 - 0.75f * (in - kShoulder / 2) / (kShoulder / 2)}; };
      side > 0 ? box(x, y0, to - x, 2.6f, at(x), at(to)) : box(-to, y0, to - x, 2.6f, at(to), at(x));
    };
    if (p.head.text.empty()) {
      line(top, -kBleed, kShoulder);
    } else {
      // (the head is in front: seen from the middle, what is under it lies nearer the edge)
      const float w = figure_width(p.head, 24, SemiBold);
      line(top, -kBleed, kIn - 8), line(top, kIn + w + 12, kShoulder);
    }
    line(kFoot - 2.6f, -kBleed, kShoulder);
  }
  _z = 0;
  if (!p.head.text.empty()) {
    const float w = figure_width(p.head, 24, SemiBold);
    Figure f = p.head;
    const Rgba c = f.level == 1 ? kLive : kQuiet;
    f.level = f.level == 2 ? 2 : 0;
    figure(from(kIn, w), top + 9, f, 24, SemiBold, c);
  }
  float room = kOut - kIn; // for what is beside the big figure
  if (!p.big.text.empty()) {
    const float w = figure_width(p.big, 52, SemiBold), u = width(p.unit, 22, Medium), gap = p.unit.empty() ? 0 : 8;
    const float x = from(kIn, w + gap + u);
    figure(x, big, p.big, 52, SemiBold, kText);
    text(x + w + gap, big, p.unit, 22, Medium, kQuiet);
    room -= w + gap + u + 12;
  }
  if (!p.beside.text.empty()) {
    const float w = figure_width(p.beside, 26, Medium), k = std::clamp(room / w, 0.6f, 1.f);
    figure(side > 0 ? kOut - w * k : -kOut, big, p.beside, 26, Medium, kText, k);
  }
  if (p.bars[0].full >= 0)
    bar(p.bars[0], bar0, 13, 22, kData, side);
  if (p.bars[1].full >= 0)
    bar(p.bars[1], bar1, 7, 11, side > 0 ? kLive : kData, side);
  for (size_t i = 0; i < rows; i++) {
    const int size = i == 0 ? 19 : 17;
    const std::string between = " \xc2\xb7 ";
    const float dot = width(between, size, Medium);
    float w = 0;
    for (const Figure &f : p.rows[i])
      w += (w > 0 ? dot : 0) + figure_width(f, size, Medium);
    const float k = std::min(1.f, (kOut - kIn + 8) / std::max(w, 1.f)); // (longer than there is room for: smaller)
    float x = from(kIn, w * k);
    const float at = first + kRow * static_cast<float>(i);
    for (size_t n = 0; n < p.rows[i].size(); n++) {
      if (n > 0)
        x = text(x, at, between, size, Medium, kQuiet, k);
      x = figure(x, at, p.rows[i][n], size, Medium, i == 0 ? kText : kQuiet, k);
    }
  }
}

// Two gimbals at the foot's middle, mode 2; y from the foot, x from the middle
void Hud::gimbals(const std::array<int, 4> &st) {
  if (st[0] < 0)
    return;
  _z = 0;
  const float g = 54, gap = 14, y = -16 - g, arm = g * 0.24f, line = 2, dot = 9;
  const auto one = [&](float x, int across, int up) {
    box(x, y, g, g, rgb(kGround, 0.5f));
    for (const auto &[cx, cy] : {std::pair(0, 0), std::pair(1, 0), std::pair(0, 1), std::pair(1, 1)}) {
      box(cx ? x + g - arm : x, cy ? y + g - line : y, arm, line, kLive);
      box(cx ? x + g - line : x, cy ? y + g - arm : y + line, line, arm - line, kLive);
    }
    const Rgba c = rgb(0xd9c4b2, 0.7f);
    box(x + g / 2 - 4, y + g / 2 - 0.5f, 8, 1, c), box(x + g / 2 - 0.5f, y + g / 2 - 4, 1, 8, c);
    const float u = std::clamp(static_cast<float>(across) / 1023.f, 0.f, 1.f), v = std::clamp(static_cast<float>(up) / 1023.f, 0.f, 1.f);
    box(x + 2 + u * (g - dot - 4), y + 2 + (1 - v) * (g - dot - 4), dot, dot, kText, kText, 0, 3);
  };
  one(-gap / 2 - g, st[3], st[2]);
  one(gap / 2, st[0], st[1]);
}

// A panel's unit (x along it from its hinge, y down from the foot, z towards the viewer) turned about its hinge at the
// screen's edge; both panels leaned about the screen's middle; then seen from kEye. side 0: flat on the screen, x from its middle
Hud::Mat Hud::wing(int side, float w, float h) const {
  const auto s = static_cast<float>(side);
  const HudMotion::Pose p = side ? _motion.pose() : HudMotion::Pose{};
  const float ct = std::cos(kTurn * s), st = std::sin(kTurn * s);
  const float cr = std::cos(p.roll), sr = std::sin(p.roll), cy = std::cos(p.turn), sy = std::sin(p.turn);
  // each row: x, y, z of a point from the screen's middle, y down, as sums of the unit's (x, y, z, 1)
  using Row = std::array<float, 4>;
  Row X{side ? ct : 1, 0, side ? st : 0, -s * w / 2}, Y{0, 1, 0, h / 2}, Z{side ? -st : 0, 0, side ? ct : 1, 0};
  const auto turn = [](Row &a, Row &b, float c, float s2) {
    for (size_t i = 0; i < 4; i++) {
      const float u = a[i], v = b[i];
      a[i] = c * u - s2 * v, b[i] = s2 * u + c * v;
    }
  };
  turn(X, Y, cr, sr), turn(X, Z, cy, sy);
  X[3] += p.x, Y[3] += p.y;
  Mat m{};
  for (size_t i = 0; i < 4; i++) {
    m[i * 4] = X[i] * kEye / (w / 2);
    m[i * 4 + 1] = -Y[i] * kEye / (h / 2);
    m[i * 4 + 3] = (i == 3 ? kEye : 0) - Z[i];
  }
  return m;
}

void Hud::draw(const Overlay &ov, int w, int h, double t) {
  _motion.step(ov.lean, t);
  const float scale = std::min(static_cast<float>(h) / 720.f, static_cast<float>(w) / kLeast);
  if (w != _w || h != _h || !(ov.quad == _quad) || !(ov.video == _video) || ov.sticks != _sticks) {
    if (const float s = std::clamp(scale, 0.4f, 3.f); s != _scale)
      bake(s), _scale = s;
    _w = w, _h = h, _quad = ov.quad, _video = ov.video, _sticks = ov.sticks;
    _v.clear();
    const auto part = [&](size_t i, const auto &make) {
      const auto first = static_cast<int>(_v.size() / kFloats);
      make();
      _parts[i] = {first, static_cast<int>(_v.size() / kFloats) - first};
    };
    part(0, [&] { panel(_quad, 1); });
    part(1, [&] { panel(_video, -1); });
    part(2, [&] { gimbals(_sticks); });
    glBindBuffer(GL_ARRAY_BUFFER, _vbo);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(_v.size() * sizeof(float)), _v.data(), GL_DYNAMIC_DRAW);
  }
  if (_v.empty())
    return;
  glViewport(0, 0, w, h);
  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  glUseProgram(_prog);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, _tex);
  glBindVertexArray(_vao);
  for (size_t i = 0; i < 3; i++)
    if (_parts[i].count > 0) {
      const Mat m = wing(i == 0 ? 1 : i == 1 ? -1 : 0, static_cast<float>(w) / scale, static_cast<float>(h) / scale);
      glUniformMatrix4fv(_u_at, 1, GL_FALSE, m.data());
      glDrawArrays(GL_TRIANGLES, _parts[i].first, _parts[i].count);
    }
  glBindVertexArray(0);
  glDisable(GL_BLEND);
}

} // namespace fpv
