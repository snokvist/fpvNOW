// SPDX-License-Identifier: GPL-2.0-only
#include "painter.h"

#include <fontconfig/fontconfig.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_GLYPH_H
#include FT_OUTLINE_H
#include FT_STROKER_H

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <sstream>
#include <stdexcept>

namespace fpv {

namespace {

constexpr int kFloats = 14; // a vertex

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

// The system's own; where it has none (a small board), the one in font/ beside the program, if there is one
Painter::File Painter::sans_serif(bool bold) {
  File file = FcInit() ? system_sans_serif(bold) : File{};
  if (file.name.empty()) {
    std::error_code ec;
    const auto own = std::filesystem::read_symlink("/proc/self/exe", ec).parent_path() / "font" / (bold ? "bold.ttf" : "regular.ttf");
    if (!ec && std::filesystem::exists(own, ec))
      file.name = own.string();
  }
  return file;
}

Painter::File Painter::system_sans_serif(bool bold) {
  File file;
  FcPattern *p = FcNameParse(reinterpret_cast<const FcChar8 *>(bold ? "sans-serif:weight=bold" : "sans-serif:weight=medium"));
  FcConfigSubstitute(nullptr, p, FcMatchPattern);
  FcDefaultSubstitute(p);
  FcResult r;
  if (FcPattern *m = FcFontMatch(nullptr, p, &r)) {
    FcChar8 *f = nullptr;
    FcBool embolden = FcFalse;
    if (FcPatternGetString(m, FC_FILE, 0, &f) == FcResultMatch)
      file.name = reinterpret_cast<const char *>(f);
    if (FcPatternGetInteger(m, FC_INDEX, 0, &file.index) != FcResultMatch)
      file.index = 0;
    file.embolden = FcPatternGetBool(m, FC_EMBOLDEN, 0, &embolden) == FcResultMatch && embolden;
    FcPatternDestroy(m);
  }
  FcPatternDestroy(p);
  return file;
}

GLuint compile_shader(GLenum kind, const char *src) {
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

GLuint link_program(const char *vs, const char *fs) {
  const GLuint g = glCreateProgram();
  glAttachShader(g, compile_shader(GL_VERTEX_SHADER, vs));
  glAttachShader(g, compile_shader(GL_FRAGMENT_SHADER, fs));
  glLinkProgram(g);
  GLint ok = 0;
  glGetProgramiv(g, GL_LINK_STATUS, &ok);
  if (!ok) {
    char log[512];
    glGetProgramInfoLog(g, sizeof log, nullptr, log);
    throw std::runtime_error(std::string("shader program: ") + log);
  }
  return g;
}

Painter::Painter() : _regular(sans_serif(false)), _bold(sans_serif(true)) {
  if (_regular.name.empty() || _bold.name.empty())
    throw std::runtime_error("no sans-serif font (fontconfig)");
  // A glyph or a drawing (shape.z < 0) takes its coverage from its texture, inside its frame if it has one; a shape, from its rounded box's distance at the pixel
  // (an outline: the distance from the box's edge band, `line` wide)
  const char *vs = "#version 300 es\n"
                   "layout(location = 0) in vec2 pos; layout(location = 1) in vec2 uv; layout(location = 2) in vec4 col;\n"
                   "layout(location = 3) in vec2 local; layout(location = 4) in vec4 shape;\n"
                   "uniform vec2 size; out vec2 t; out vec4 c; out vec2 l; out vec4 s;\n"
                   "void main() { t = uv; c = col; l = local; s = shape;\n"
                   "  gl_Position = vec4(pos.x / size.x * 2.0 - 1.0, 1.0 - pos.y / size.y * 2.0, 0.0, 1.0); }\n";
  const char *fs = "#version 300 es\n"
                   "precision mediump float;\n"
                   "in vec2 t; in vec4 c; in vec2 l; in vec4 s; uniform sampler2D atlas; out vec4 o;\n"
                   "float box(float r) { vec2 q = abs(l) - s.xy + r; return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r; }\n"
                   "void main() {\n"
                   "  float a;\n"
                   "  if (s.z < 0.0) {\n"
                   "    a = texture(atlas, t).r;\n"
                   "    if (s.w > 0.0) a *= clamp(0.5 - box(s.w), 0.0, 1.0);\n"
                   "  } else {\n"
                   "    float d = box(s.z);\n"
                   "    if (s.w > 0.0) d = abs(d + s.w * 0.5) - s.w * 0.5;\n"
                   "    a = clamp(0.5 - d, 0.0, 1.0);\n"
                   "  }\n"
                   "  o = vec4(c.rgb, c.a * a);\n"
                   "}\n";
  _prog = link_program(vs, fs);
  _u_size = glGetUniformLocation(_prog, "size");
  glGenVertexArrays(1, &_vao);
  glGenBuffers(1, &_vbo);
  glBindVertexArray(_vao);
  glBindBuffer(GL_ARRAY_BUFFER, _vbo);
  const int sizes[5] = {2, 2, 4, 2, 4};
  size_t off = 0;
  for (int a = 0; a < 5; a++) {
    glEnableVertexAttribArray(a);
    glVertexAttribPointer(a, sizes[a], GL_FLOAT, GL_FALSE, kFloats * sizeof(float), reinterpret_cast<void *>(off * sizeof(float)));
    off += sizes[a];
  }
  glBindVertexArray(0);
  // (shapes sample nothing, but something has to be bound)
  glGenTextures(1, &_none);
  glBindTexture(GL_TEXTURE_2D, _none);
  const uint8_t zero = 0;
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, 1, 1, 0, GL_RED, GL_UNSIGNED_BYTE, &zero);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
}

Painter::~Painter() {
  for (auto &[key, f] : _fonts)
    glDeleteTextures(1, &f->tex);
  for (auto &[name, m] : _masks)
    glDeleteTextures(1, &m.tex);
  glDeleteTextures(1, &_none);
  glDeleteBuffers(1, &_vbo);
  glDeleteVertexArrays(1, &_vao);
  glDeleteProgram(_prog);
}

Painter::Font &Painter::font(int px, Face face) {
  px = std::clamp(px, 6, 160);
  auto &f = _fonts[{px, face}];
  if (!f) {
    f = std::make_unique<Font>();
    bake(*f, px, face);
  }
  return *f;
}

void Painter::bake(Font &f, int px, Face kind) {
  const File &file = kind == Face::Regular ? _regular : _bold;
  FT_Library lib;
  FT_Face face;
  if (FT_Init_FreeType(&lib) || FT_New_Face(lib, file.name.c_str(), file.index, &face))
    throw std::runtime_error("FreeType: cannot open " + file.name);
  FT_Set_Pixel_Sizes(face, 0, static_cast<FT_UInt>(px));
  FT_Stroker grow = nullptr;
  if (kind == Face::Edge) {
    if (FT_Stroker_New(lib, &grow))
      throw std::runtime_error("FreeType makes no outlines");
    FT_Stroker_Set(grow, std::max(96L, std::lround(px * 64 * 0.11)), FT_STROKER_LINECAP_ROUND, FT_STROKER_LINEJOIN_ROUND, 0);
  }
  // Glyphs on shelves in an atlas 1024 wide
  const int aw = 1024;
  std::vector<uint8_t> atlas(static_cast<size_t>(aw) * 1024, 0);
  int x = 0, y = 0, shelf = 0, ah = 1;
  f.g.assign(256, Glyph{});
  std::vector<std::pair<int, int>> at(256, {0, 0});
  for (uint32_t cp = 32; cp < 256; cp++) {
    if ((cp >= 127 && cp < 160) || FT_Load_Char(face, cp, kind == Face::Regular ? FT_LOAD_DEFAULT : FT_LOAD_NO_BITMAP))
      continue;
    if (kind != Face::Regular && file.embolden && face->glyph->format == FT_GLYPH_FORMAT_OUTLINE)
      FT_Outline_Embolden(&face->glyph->outline, px * 64 / 24);
    FT_Glyph drawn;
    if (FT_Get_Glyph(face->glyph, &drawn))
      continue;
    if ((grow && FT_Glyph_StrokeBorder(&drawn, grow, false, true)) || FT_Glyph_To_Bitmap(&drawn, FT_RENDER_MODE_NORMAL, nullptr, true)) {
      FT_Done_Glyph(drawn);
      continue;
    }
    const auto *const made = reinterpret_cast<FT_BitmapGlyph>(drawn);
    const FT_Bitmap &b = made->bitmap;
    Glyph &g = f.g[cp];
    g.w = static_cast<int>(b.width), g.h = static_cast<int>(b.rows);
    g.left = made->left, g.top = made->top;
    g.advance = static_cast<float>(face->glyph->advance.x) / 64.f;
    if (x + g.w + 1 > aw)
      x = 0, y += shelf + 1, shelf = 0;
    if (y + g.h > 1024) {
      g = Glyph{};
      FT_Done_Glyph(drawn);
      break;
    }
    for (int r = 0; r < g.h; r++)
      for (int c = 0; c < g.w; c++)
        atlas[(y + r) * aw + x + c] = b.buffer[r * b.pitch + c];
    at[cp] = {x, y};
    x += g.w + 1;
    shelf = std::max(shelf, g.h);
    ah = std::max(ah, y + g.h);
    FT_Done_Glyph(drawn);
  }
  FT_Stroker_Done(grow);
  FT_Done_Face(face);
  FT_Done_FreeType(lib);
  for (uint32_t cp = 0; cp < 256; cp++) {
    Glyph &g = f.g[cp];
    g.u0 = static_cast<float>(at[cp].first) / aw, g.v0 = static_cast<float>(at[cp].second) / ah;
    g.u1 = static_cast<float>(at[cp].first + g.w) / aw, g.v1 = static_cast<float>(at[cp].second + g.h) / ah;
  }
  glGenTextures(1, &f.tex);
  glBindTexture(GL_TEXTURE_2D, f.tex);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, aw, ah, 0, GL_RED, GL_UNSIGNED_BYTE, atlas.data());
  glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}

void Painter::push(GLuint tex, const float *v, size_t floats) {
  const size_t first = _v.size() / kFloats;
  _v.insert(_v.end(), v, v + floats);
  if (!_runs.empty() && _runs.back().tex == tex)
    _runs.back().count += floats / kFloats;
  else
    _runs.push_back({tex, first, floats / kFloats});
}

float Painter::width(const std::string &t, int px, Face face) {
  const Font &f = font(px, face);
  float w = 0;
  for (size_t i = 0; i < t.size();) {
    uint32_t cp = next_cp(t, i);
    if (cp >= 256 || f.g[cp].advance <= 0)
      cp = '?';
    w += f.g[cp].advance;
  }
  return w;
}

std::vector<std::string> Painter::wrap(const std::string &text, int px, float width, Face face) {
  std::vector<std::string> lines;
  std::istringstream paras(text);
  std::string para;
  while (std::getline(paras, para)) {
    std::istringstream words(para);
    std::string word, line;
    while (words >> word) {
      const std::string next = line.empty() ? word : line + " " + word;
      if (!line.empty() && this->width(next, px, face) > width) {
        lines.push_back(line);
        line = word;
      } else {
        line = next;
      }
      while (line.size() > 1 && this->width(line, px, face) > width) { // (a word too long for a line, as a file's path: broken)
        size_t n = line.size() - 1;
        while (n > 1 && ((line[n] & 0xC0) == 0x80 || this->width(line.substr(0, n), px, face) > width)) // (a UTF-8 character stays whole)
          n--;
        lines.push_back(line.substr(0, n));
        line.erase(0, n);
      }
    }
    lines.push_back(line);
  }
  return lines;
}

float Painter::text(float x, float y, const std::string &t, int px, Rgba c, Face face) {
  const Font &f = font(px, face);
  x = std::round(x), y = std::round(y);
  for (size_t i = 0; i < t.size();) {
    uint32_t cp = next_cp(t, i);
    if (cp >= 256 || f.g[cp].advance <= 0)
      cp = '?';
    const Glyph &g = f.g[cp];
    if (g.w > 0) {
      const float x0 = std::round(x) + static_cast<float>(g.left), y0 = y - static_cast<float>(g.top);
      const float x1 = x0 + static_cast<float>(g.w), y1 = y0 + static_cast<float>(g.h);
      const float q[6][4] = {{x0, y0, g.u0, g.v0}, {x1, y0, g.u1, g.v0}, {x0, y1, g.u0, g.v1},
                             {x1, y0, g.u1, g.v0}, {x1, y1, g.u1, g.v1}, {x0, y1, g.u0, g.v1}};
      float v[6 * kFloats];
      for (int k = 0; k < 6; k++) {
        const float vv[kFloats] = {q[k][0], q[k][1], q[k][2], q[k][3], c.r, c.g, c.b, c.a, 0, 0, 0, 0, -1, 0};
        std::copy(vv, vv + kFloats, v + k * kFloats);
      }
      push(f.tex, v, sizeof v / sizeof(float));
    }
    x += g.advance;
  }
  return x;
}

void Painter::line(float x0, float y0, float x1, float y1, float wide, Rgba c) {
  const float dx = x1 - x0, dy = y1 - y0, n = std::hypot(dx, dy);
  if (n > 0)
    shape((x0 + x1 - n) / 2, (y0 + y1 - wide) / 2, n, wide, c, 0, 0, dx / n, dy / n);
}

void Painter::shape(float x, float y, float w, float h, Rgba c, float r, float line, float ux, float uy) {
  if (w <= 0 || h <= 0)
    return;
  r = std::clamp(r, 0.f, std::min(w, h) / 2);
  const float hw = w / 2, hh = h / 2, mx = x + hw, my = y + hh, a = hw + 1, b = hh + 1; // (a pixel round it for the edge's soft half)
  const float q[6][2] = {{-a, -b}, {a, -b}, {-a, b}, {a, -b}, {a, b}, {-a, b}};
  float v[6 * kFloats];
  for (int k = 0; k < 6; k++) {
    const float lx = q[k][0], ly = q[k][1];
    const float vv[kFloats] = {mx + lx * ux - ly * uy, my + lx * uy + ly * ux, 0, 0, c.r, c.g, c.b, c.a, lx, ly, hw, hh, r, line};
    std::copy(vv, vv + kFloats, v + k * kFloats);
  }
  // (a shape samples nothing: it joins whatever run is open)
  push(_runs.empty() ? _none : _runs.back().tex, v, sizeof v / sizeof(float));
}

Painter::Mask Painter::drawing(const std::string &name, const char *path, int px, float box) {
  Mask &m = _masks[name];
  if (m.tex && m.px == px)
    return m;
  std::vector<FT_Vector> at;
  std::vector<char> tag;
  std::vector<short> ends; // (each contour's last point)
  char is = 0;
  int numbers = 0;
  const float k = static_cast<float>(px) / box;
  float x = 0;
  for (const char *s = path, *const last = path + std::strlen(path); s < last;) {
    if (*s == 'Z') {
      ends.push_back(static_cast<short>(at.size() - 1)), s++;
    } else if (*s == 'M' || *s == 'L' || *s == 'C') {
      is = *s++, numbers = 0;
    } else if (*s == ' ') {
      s++;
    } else {
      float v = 0;
      const auto [next, bad] = std::from_chars(s, last, v); // (whatever the locale)
      if (bad != std::errc())
        throw std::runtime_error("a drawing's path: " + name);
      s = next;
      if (numbers++ % 2 == 0) {
        x = v * k;
        continue;
      }
      at.push_back({std::lround(x * 64), std::lround((static_cast<float>(px) - v * k) * 64)}); // (FreeType's y goes up)
      tag.push_back(is == 'C' && numbers % 6 != 0 ? FT_CURVE_TAG_CUBIC : FT_CURVE_TAG_ON);
    }
  }
  FT_Library lib;
  if (FT_Init_FreeType(&lib))
    throw std::runtime_error("FreeType does not start");
  FT_Outline o{};
  o.n_points = static_cast<short>(at.size()), o.n_contours = static_cast<short>(ends.size());
  o.points = at.data(), o.tags = reinterpret_cast<decltype(o.tags)>(tag.data()), o.contours = reinterpret_cast<decltype(o.contours)>(ends.data());
  o.flags = FT_OUTLINE_EVEN_ODD_FILL;
  std::vector<uint8_t> bits(static_cast<size_t>(px) * px, 0);
  FT_Bitmap b{};
  b.rows = b.width = static_cast<unsigned>(px), b.pitch = px, b.buffer = bits.data();
  b.num_grays = 256, b.pixel_mode = FT_PIXEL_MODE_GRAY;
  const FT_Error e = FT_Outline_Get_Bitmap(lib, &o, &b);
  FT_Done_FreeType(lib);
  if (e)
    throw std::runtime_error("FreeType does not draw " + name);
  if (!m.tex)
    glGenTextures(1, &m.tex);
  m.px = px;
  glBindTexture(GL_TEXTURE_2D, m.tex);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, px, px, 0, GL_RED, GL_UNSIGNED_BYTE, bits.data());
  glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); // (one to one but for while it moves)
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  return m;
}

void Painter::mask(const Mask &m, float x, float y, Rgba c, float turn, const Rounded *inside) {
  const float half = static_cast<float>(m.px) / 2, co = std::cos(turn), si = std::sin(turn);
  const Rounded in = inside ? *inside : Rounded{};
  constexpr float q[6][2] = {{-1, -1}, {1, -1}, {-1, 1}, {1, -1}, {1, 1}, {-1, 1}};
  float v[6 * kFloats];
  for (int k = 0; k < 6; k++) {
    const float a = q[k][0] * half, b = q[k][1] * half, px = x + half + a * co - b * si, py = y + half + a * si + b * co;
    const float vv[kFloats] = {px, py, q[k][0] < 0 ? 0.f : 1.f, q[k][1] < 0 ? 0.f : 1.f, c.r, c.g, c.b, c.a, px - in.x - in.w / 2, py - in.y - in.h / 2, in.w / 2, in.h / 2, -1, in.r};
    std::copy(vv, vv + kFloats, v + k * kFloats);
  }
  push(m.tex, v, sizeof v / sizeof(float));
}

void Painter::rect(float x, float y, float w, float h, Rgba c, float r) { shape(x, y, w, h, c, r, 0); }

void Painter::outline(float x, float y, float w, float h, Rgba c, float r, float line) { shape(x, y, w, h, c, r, line); }

void Painter::draw(int w, int h) {
  if (_v.empty())
    return;
  glViewport(0, 0, w, h);
  glEnable(GL_BLEND);
  glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA); // (over nothing it is premultiplied: a hole with the picture's layer behind it)
  glUseProgram(_prog);
  glUniform2f(_u_size, static_cast<float>(w), static_cast<float>(h));
  glActiveTexture(GL_TEXTURE0);
  glBindVertexArray(_vao);
  glBindBuffer(GL_ARRAY_BUFFER, _vbo);
  glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(_v.size() * sizeof(float)), _v.data(), GL_STREAM_DRAW);
  for (const Run &r : _runs) {
    glBindTexture(GL_TEXTURE_2D, r.tex);
    glDrawArrays(GL_TRIANGLES, static_cast<GLint>(r.first), static_cast<GLsizei>(r.count));
  }
  glBindVertexArray(0);
  glDisable(GL_BLEND);
  _v.clear();
  _runs.clear();
}

} // namespace fpv
