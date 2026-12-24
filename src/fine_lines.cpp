// SPDX-License-Identifier: GPL-2.0-only
#include "fine_lines.h"

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

#include <fpvdroid/analog.h>

#include "painter.h"
#include "../third_party/nnedi3/nnedi3_8x4_16.h"

namespace fpv {

namespace {

// The network's sums over the neighbourhood (w[0..7]: its pixels, four to a vector), four neurons to a line:
//   vec4 name_g = bias + M0 * w[0] + ... + M7 * w[7];
void sums(std::string &to, const char *name, const float (&k)[nnedi3::kNeurons][nnedi3::kAcross * nnedi3::kDown],
          const float (&bias)[nnedi3::kNeurons]) {
  char b[64];
  const auto put = [&](float v, const char *after) { std::snprintf(b, sizeof b, "%.7e%s", static_cast<double>(v), after), to += b; };
  for (int g = 0; g < nnedi3::kNeurons; g += 4) {
    to += std::string("  vec4 ") + name + std::to_string(g / 4) + " = vec4(";
    for (int n = 0; n < 4; n++) put(bias[g + n], n < 3 ? "," : ")");
    for (int i = 0; i < nnedi3::kAcross * nnedi3::kDown; i += 4) {
      to += "\n    + mat4(";
      for (int c = 0; c < 4; c++) // (a column: one pixel's weights, for the four neurons)
        for (int n = 0; n < 4; n++) put(k[g + n][i + c], c * 4 + n < 15 ? "," : ")");
      to += " * w[" + std::to_string(i / 4) + "]";
    }
    to += ";\n";
  }
}

std::string fragment() {
  std::string s = R"(#version 300 es
precision highp float; precision highp int; precision highp sampler2D;
// now: the field in hand's frame; before: the last field of its kind; other, other2: the last two of the other kind
uniform sampler2D now, before, other, other2;
uniform int own;     // the parity of the field's own lines
uniform ivec3 rows;  // the picture's lines [x, y) (the rest of the frame is black); those of the field that are in: [x, z)
uniform sampler2D noise; // each line's noise over carrier
out vec4 o;
float bright(sampler2D t, int x, int y) { return dot(texelFetch(t, ivec2(x, y), 0).rgb, vec3(0.299, 0.587, 0.114)); }
int right;
// how far a line is from what it was, the most of the pixel and the two beside it
float moved(sampler2D a, sampler2D b, int x, int y) {
  float m = 0.0;
  for (int i = -1; i <= 1; i++) { int u = clamp(x + i, 0, right); m = max(m, abs(bright(a, u, y) - bright(b, u, y))); }
  return m;
}
void main() {
  ivec2 at = ivec2(gl_FragCoord.xy);
  int x = at.x, y = at.y;
  vec3 smoothed = texelFetch(now, at, 0).rgb;
  o = vec4(smoothed, 1.0);
  right = textureSize(now, 0).x - 1;
  if ((y & 1) == own || y < rows.x || y >= rows.y || (y + 3 >= rows.z && rows.z < rows.y)) return;
  // a line held (Hide static rows) is the picture before's, to the bit: so it is taken as it is, and stands still
  bool held = true;
  for (int j = max(y - 1, 0); j <= min(y + 1, rows.z - 1); j++)
    for (int i = -1; i <= 1; i++) { ivec2 p = ivec2(clamp(x + i, 0, right), j); held = held && texelFetch(now, p, 0).rgb == texelFetch(other, p, 0).rgb; }
  if (held) return;
  // the picture's first and last lines of the field's own
  int top = rows.x + own, foot = rows.y - 2 + own;
  // the neighbourhood: four of the field's lines, two either side, and of each the pixels from 3 before to 4 after
  vec4 w[8];
  for (int r = 0; r < 4; r++) {
    int l = clamp(y - 3 + 2 * r, top, foot);
    for (int h = 0; h < 2; h++)
      for (int i = 0; i < 4; i++) w[2 * r + h][i] = bright(now, clamp(x - 3 + 4 * h + i, 0, right), l);
  }
  float a = w[2].w, b = w[4].w; // (the pixels straight above and below)
  float mean = 0.0, sq = 0.0;
  for (int i = 0; i < 8; i++) mean += dot(w[i], vec4(1.0 / 32.0));
  for (int i = 0; i < 8; i++) { w[i] -= mean; sq += dot(w[i], w[i]); }
  float sd = sqrt(sq / 32.0), v = mean;
  if (sd > 0.001) {
    for (int i = 0; i < 8; i++) w[i] /= sd;
)";
  sums(s, "s", nnedi3::kSoftmax, nnedi3::kSoftmaxBias);
  sums(s, "e", nnedi3::kElliott, nnedi3::kElliottBias);
  s += R"(
    float most = max(max(max(s0.x, s0.y), max(s0.z, s0.w)), max(max(s1.x, s1.y), max(s1.z, s1.w)));
    most = max(most, max(max(max(s2.x, s2.y), max(s2.z, s2.w)), max(max(s3.x, s3.y), max(s3.z, s3.w))));
    vec4 p0 = exp(s0 - most), p1 = exp(s1 - most), p2 = exp(s2 - most), p3 = exp(s3 - most);
    float says = dot(p0, e0 / (1.0 + abs(e0))) + dot(p1, e1 / (1.0 + abs(e1))) + dot(p2, e2 / (1.0 + abs(e2))) + dot(p3, e3 / (1.0 + abs(e3)));
    v += 5.0 * sd * says / dot(p0 + p1 + p2 + p3, vec4(1.0));
  }
  v = clamp(v, 0.0, 1.0);
  // the bound: Smooth lines' own (deinterlace.cpp there)
  float c = bright(other, x, y), u = bright(other, x, y - 2 < rows.x ? y : y - 2), d = bright(other, x, y + 2 < rows.y ? y + 2 : y);
  float over = min(min(max(c - a, 0.0), max(c - b, 0.0)), max(max(u - a, 0.0), max(d - b, 0.0)));
  float under = min(min(max(a - c, 0.0), max(b - c, 0.0)), max(max(a - u, 0.0), max(b - d, 0.0)));
  float reach = max(max(moved(now, before, x, max(y - 1, top)), moved(now, before, x, min(y + 1, foot))), moved(other, other2, x, y));
  reach = max(reach, 2.0 * max(over, under));
  v = clamp(v, c - reach, c + reach);
  // On a noisy line half of it, half of Smooth lines': the network takes noise for detail. MEASURED against the pictures
  // sent, all of it: 1.6 to 1.9 dB nearer than Smooth lines on a clean signal, and from 0.4 nearer to 0.7 further off
  // at 3 dB; half of it there: 0.0 to 0.5 nearer
  float share = mix(1.0, 0.5, smoothstep(0.02, 0.25, texelFetch(noise, ivec2(0, y), 0).r));
  o = vec4(smoothed + share * (v - dot(smoothed, vec3(0.299, 0.587, 0.114))), 1.0);
}
)";
  return s;
}

GLuint new_texture() {
  GLuint t = 0;
  glGenTextures(1, &t);
  glBindTexture(GL_TEXTURE_2D, t);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  return t;
}

} // namespace

FineLines::FineLines() {
  _prog = link_program("#version 300 es\n"
                       "void main() { gl_Position = vec4(vec2(gl_VertexID & 1, gl_VertexID >> 1) * 2.0 - 1.0, 0.0, 1.0); }\n",
                       fragment().c_str());
  glUseProgram(_prog);
  const char *names[] = {"now", "before", "other", "other2", "noise"};
  for (int i = 0; i < 5; i++)
    glUniform1i(glGetUniformLocation(_prog, names[i]), i);
  _u_own = glGetUniformLocation(_prog, "own");
  _u_rows = glGetUniformLocation(_prog, "rows");
  glGenFramebuffers(1, &_fbo);
  for (GLuint &t : _tex)
    t = new_texture();
}

FineLines::~FineLines() {
  glDeleteTextures(5, _tex);
  glDeleteFramebuffers(1, &_fbo);
  glDeleteProgram(_prog);
}

void FineLines::size(int w, int h) {
  _w = w, _h = h, _done = 0;
  const std::vector<uint8_t> black(static_cast<size_t>(w) * h * 4);
  for (int i = 0; i < 5; i++) {
    glBindTexture(GL_TEXTURE_2D, _tex[i]);
    if (i < 4)
      glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, black.data());
    else
      glTexImage2D(GL_TEXTURE_2D, 0, GL_R32F, 1, h, 0, GL_RED, GL_FLOAT, black.data());
  }
}

void FineLines::put(GLuint to, const uint8_t *px, const float *q, int width, int height, int y0, int y1, int done,
                    uint64_t field, bool upper) {
  if (width != _w || height != _h)
    size(width, height);
  if (field != _field) {
    if (_done < _h) { // its last lines: come together with this one's first, or lost (then as the picture has them there)
      if (field == _field + 1 && y1 > done)
        lines(to, px, q, _done, _h);
      else
        upload(px, _done, _h);
    }
    _field = field, _upper = upper, _done = 0, _newest[upper] ^= 1;
  }
  lines(to, px, q, std::min(y0, _done), std::min(y1, done));
}

// Lines [y0, y1) into the texture of the field in hand
void FineLines::upload(const uint8_t *px, int y0, int y1) {
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, _tex[2 * _upper + _newest[_upper]]);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, y0, _w, y1 - y0, GL_RGBA, GL_UNSIGNED_BYTE, px + static_cast<size_t>(y0) * _w * 4);
  _done = y1;
}

// Lines [y0, y1) of the field in hand: into its texture, and the picture's lines that can now be made
void FineLines::lines(GLuint to, const uint8_t *px, const float *q, int y0, int y1) {
  if (y1 <= y0)
    return;
  const int mine = 2 * _upper, others = 2 - mine; // (each kind's two, in _tex)
  const GLuint in[5] = {_tex[mine + _newest[_upper]], _tex[mine + !_newest[_upper]], _tex[others + _newest[!_upper]], _tex[others + !_newest[!_upper]], _tex[4]};
  for (int i = 0; i < 5; i++) {
    glActiveTexture(GL_TEXTURE0 + static_cast<GLenum>(i));
    glBindTexture(GL_TEXTURE_2D, in[i]);
  }
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, y0, 1, y1 - y0, GL_RED, GL_FLOAT, q + y0);
  upload(px, y0, y1);
  const kp::PictureWindow &win = (_h == kp::kPal.window.frame_lines() ? kp::kPal : kp::kNtsc).window;
  glUseProgram(_prog);
  glUniform1i(_u_own, _upper ? 0 : 1);
  glUniform3i(_u_rows, 2 * win.lit_from, 2 * win.lit_to, y1);
  glBindFramebuffer(GL_FRAMEBUFFER, _fbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, to, 0);
  const int from = std::max(y0 - 3, 0); // (the lines that waited for these)
  glViewport(0, 0, _w, _h);
  glEnable(GL_SCISSOR_TEST);
  glScissor(0, from, _w, y1 - from);
  glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
  glDisable(GL_BLEND);
  glBindVertexArray(0);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  glDisable(GL_SCISSOR_TEST);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

} // namespace fpv
