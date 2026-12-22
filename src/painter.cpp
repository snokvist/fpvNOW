// SPDX-License-Identifier: GPL-2.0-only
#include "painter.h"

#include <fontconfig/fontconfig.h>
#include <ft2build.h>
#include FT_FREETYPE_H

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace fpv {

namespace {

std::string sans_serif() {
  std::string file;
  if (!FcInit())
    return file;
  FcPattern *p = FcNameParse(reinterpret_cast<const FcChar8 *>("sans-serif:weight=medium"));
  FcConfigSubstitute(nullptr, p, FcMatchPattern);
  FcDefaultSubstitute(p);
  FcResult r;
  if (FcPattern *m = FcFontMatch(nullptr, p, &r)) {
    FcChar8 *f = nullptr;
    if (FcPatternGetString(m, FC_FILE, 0, &f) == FcResultMatch)
      file = reinterpret_cast<const char *>(f);
    FcPatternDestroy(m);
  }
  FcPatternDestroy(p);
  return file;
}

GLuint compile(GLenum kind, const char *src) {
  GLuint s = glCreateShader(kind);
  glShaderSource(s, 1, &src, nullptr);
  glCompileShader(s);
  GLint ok = 0;
  glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
  if (!ok) {
    char log[512];
    glGetShaderInfoLog(s, sizeof log, nullptr, log);
    throw std::runtime_error(std::string("shader: ") + log);
  }
  return s;
}

// The next code point of UTF-8 text (Latin-1 is all that is drawn; anything else comes out as '?')
uint32_t next_cp(const std::string &s, size_t &i) {
  const auto c = static_cast<unsigned char>(s[i++]);
  if (c < 0x80)
    return c;
  if ((c & 0xe0) == 0xc0 && i < s.size())
    return ((c & 0x1fu) << 6) | (static_cast<unsigned char>(s[i++]) & 0x3fu);
  while (i < s.size() && (static_cast<unsigned char>(s[i]) & 0xc0) == 0x80)
    i++;
  return '?';
}

} // namespace

Painter::Painter() : _font(sans_serif()) {
  if (_font.empty())
    throw std::runtime_error("no sans-serif font (fontconfig)");
  const char *vs = "#version 300 es\n"
                   "layout(location = 0) in vec2 pos; layout(location = 1) in vec2 uv; layout(location = 2) in vec4 col;\n"
                   "uniform vec2 size; out vec2 t; out vec4 c;\n"
                   "void main() { t = uv; c = col;\n"
                   "  gl_Position = vec4(pos.x / size.x * 2.0 - 1.0, 1.0 - pos.y / size.y * 2.0, 0.0, 1.0); }\n";
  const char *fs = "#version 300 es\n"
                   "precision mediump float;\n"
                   "in vec2 t; in vec4 c; uniform sampler2D atlas; out vec4 o;\n"
                   "void main() { o = vec4(c.rgb, c.a * texture(atlas, t).r); }\n";
  _prog = glCreateProgram();
  glAttachShader(_prog, compile(GL_VERTEX_SHADER, vs));
  glAttachShader(_prog, compile(GL_FRAGMENT_SHADER, fs));
  glLinkProgram(_prog);
  _u_size = glGetUniformLocation(_prog, "size");
  glGenVertexArrays(1, &_vao);
  glGenBuffers(1, &_vbo);
  glBindVertexArray(_vao);
  glBindBuffer(GL_ARRAY_BUFFER, _vbo);
  for (int a = 0; a < 3; a++)
    glEnableVertexAttribArray(a);
  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 8 * sizeof(float), nullptr);
  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 8 * sizeof(float), reinterpret_cast<void *>(2 * sizeof(float)));
  glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, 8 * sizeof(float), reinterpret_cast<void *>(4 * sizeof(float)));
  glBindVertexArray(0);
  glGenTextures(1, &_tex);
}

Painter::~Painter() {
  glDeleteTextures(1, &_tex);
  glDeleteBuffers(1, &_vbo);
  glDeleteVertexArrays(1, &_vao);
  glDeleteProgram(_prog);
}

void Painter::fit(int height) {
  // fpvDROID's 12.5 sp figures and 11 sp labels come to about 3 % of a phone's height; a desktop screen, seen from
  // further away in proportion to its size, needs less
  const int normal = std::clamp(static_cast<int>(std::lround(height * 0.021)), 13, 56);
  const int small = std::max(10, static_cast<int>(std::lround(normal * 11 / 12.5)));
  if (normal == _px[Normal] && small == _px[Small])
    return;
  _px[Normal] = normal, _px[Small] = small;
  bake();
}

void Painter::bake() {
  FT_Library lib;
  FT_Face face;
  if (FT_Init_FreeType(&lib) || FT_New_Face(lib, _font.c_str(), 0, &face))
    throw std::runtime_error("FreeType: cannot open " + _font);
  // Glyphs on shelves in a 1024-wide atlas; a white 2 x 2 at its top left for the rectangles
  const int aw = 1024;
  std::vector<uint8_t> atlas(static_cast<size_t>(aw) * 1024, 0);
  int x = 4, y = 0, shelf = 4, ah = 0;
  for (int yy = 0; yy < 2; yy++)
    for (int xx = 0; xx < 2; xx++)
      atlas[yy * aw + xx] = 255;
  struct Placed {
    int s;
    uint32_t cp;
    int x, y;
  };
  std::vector<Placed> placed;
  for (int s = 0; s < kSizes; s++) {
    _g[s].assign(256, Glyph{});
    FT_Set_Pixel_Sizes(face, 0, static_cast<FT_UInt>(_px[s]));
    for (uint32_t cp = 32; cp < 256; cp++) {
      if (cp >= 127 && cp < 160)
        continue;
      if (FT_Load_Char(face, cp, FT_LOAD_RENDER))
        continue;
      const FT_Bitmap &b = face->glyph->bitmap;
      Glyph &g = _g[s][cp];
      g.w = static_cast<int>(b.width), g.h = static_cast<int>(b.rows);
      g.left = face->glyph->bitmap_left, g.top = face->glyph->bitmap_top;
      g.advance = static_cast<float>(face->glyph->advance.x) / 64.f;
      if (x + g.w + 1 > aw)
        x = 0, y += shelf + 1, shelf = 0;
      if (y + g.h > 1024)
        break; // (does not happen at these sizes)
      for (int r = 0; r < g.h; r++)
        for (int c = 0; c < g.w; c++)
          atlas[(y + r) * aw + x + c] = b.buffer[r * b.pitch + c];
      placed.push_back({s, cp, x, y});
      x += g.w + 1;
      shelf = std::max(shelf, g.h);
      ah = std::max(ah, y + g.h);
    }
  }
  FT_Done_Face(face);
  FT_Done_FreeType(lib);
  ah = std::max(ah, 2);
  for (const Placed &p : placed) {
    Glyph &g = _g[p.s][p.cp];
    g.u0 = static_cast<float>(p.x) / aw, g.v0 = static_cast<float>(p.y) / ah;
    g.u1 = static_cast<float>(p.x + g.w) / aw, g.v1 = static_cast<float>(p.y + g.h) / ah;
  }
  _white_u = 1.f / aw, _white_v = 1.f / ah;
  glBindTexture(GL_TEXTURE_2D, _tex);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, aw, ah, 0, GL_RED, GL_UNSIGNED_BYTE, atlas.data());
  glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}

const Painter::Glyph *Painter::glyph(uint32_t cp, Size s) const {
  if (cp >= 256 || _g[s].empty())
    cp = '?';
  const Glyph &g = _g[s][cp];
  return g.advance > 0 ? &g : (_g[s]['?'].advance > 0 ? &_g[s]['?'] : nullptr);
}

float Painter::width(const std::string &t, Size s, float spacing) const {
  float w = 0;
  for (size_t i = 0; i < t.size();)
    if (const Glyph *g = glyph(next_cp(t, i), s))
      w += g->advance + spacing;
  return w > 0 ? w - spacing : 0;
}

void Painter::quad(float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1, Rgba c) {
  const float q[6][4] = {{x0, y0, u0, v0}, {x1, y0, u1, v0}, {x0, y1, u0, v1}, {x1, y0, u1, v0}, {x1, y1, u1, v1}, {x0, y1, u0, v1}};
  for (const auto &p : q)
    _v.insert(_v.end(), {p[0], p[1], p[2], p[3], c.r, c.g, c.b, c.a});
}

float Painter::text(float x, float y, const std::string &t, Size s, Rgba c, float spacing) {
  x = std::round(x), y = std::round(y);
  for (size_t i = 0; i < t.size();) {
    const Glyph *g = glyph(next_cp(t, i), s);
    if (!g)
      continue;
    if (g->w > 0) {
      const float x0 = std::round(x) + static_cast<float>(g->left), y0 = y - static_cast<float>(g->top);
      quad(x0, y0, x0 + static_cast<float>(g->w), y0 + static_cast<float>(g->h), g->u0, g->v0, g->u1, g->v1, c);
    }
    x += g->advance + spacing;
  }
  return x;
}

void Painter::rect(float x, float y, float w, float h, Rgba c) {
  quad(x, y, x + w, y + h, _white_u * 0.5f, _white_v * 0.5f, _white_u * 0.5f, _white_v * 0.5f, c);
}

void Painter::draw(int w, int h) {
  if (_v.empty())
    return;
  glViewport(0, 0, w, h);
  glEnable(GL_BLEND);
  glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
  glUseProgram(_prog);
  glUniform2f(_u_size, static_cast<float>(w), static_cast<float>(h));
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, _tex);
  glBindVertexArray(_vao);
  glBindBuffer(GL_ARRAY_BUFFER, _vbo);
  glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(_v.size() * sizeof(float)), _v.data(), GL_STREAM_DRAW);
  glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(_v.size() / 8));
  glBindVertexArray(0);
  glDisable(GL_BLEND);
  _v.clear();
}

} // namespace fpv
