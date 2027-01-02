// SPDX-License-Identifier: GPL-2.0-only
#include "stick_line_painter.h"

#include <algorithm>
#include <cmath>

#include "painter.h" // link_program

namespace fpv {

namespace {

constexpr float kEdge = 1.4f; // the outline, of 720 to the picture's width

float reach(const StickLine::Head &h, int w) { return (h.wide / 2 + kEdge) * static_cast<float>(w) / 720 + 1.5f; } // (pixels from its strokes' middle to where nothing is left)

} // namespace

StickLinePainter::StickLinePainter() {
  // A rectangle about each arrowhead; each pixel by how far it is from the two strokes. Orange and black are mixed first and seen through as one: no black
  // behind the orange
  const char *vs = "#version 300 es\n"
                   "uniform vec2 size; uniform vec4 at; uniform vec2 tip; uniform vec4 look; out highp vec2 p;\n"
                   "void main() {\n"
                   "  vec2 a = min(min(at.xy, at.zw), tip) - look.z, b = max(max(at.xy, at.zw), tip) + look.z;\n"
                   "  p = mix(a, b, vec2(gl_VertexID & 1, gl_VertexID >> 1));\n"
                   "  gl_Position = vec4(p / size * 2.0, 0.0, 1.0);\n"
                   "}\n";
  const char *fs = "#version 300 es\n"
                   "precision highp float;\n"
                   "uniform vec4 at; uniform vec2 tip; uniform vec4 look; in vec2 p; out vec4 o;\n"
                   "float far(vec2 a) { vec2 d = tip - a, q = p - a; return length(q - d * clamp(dot(q, d) / max(dot(d, d), 1e-6), 0.0, 1.0)); }\n"
                   "void main() {\n"
                   "  float d = min(far(at.xy), far(at.zw)), all = clamp(0.5 + look.y - d, 0.0, 1.0), inner = clamp(0.5 + look.x - d, 0.0, 1.0);\n"
                   "  o = vec4(vec3(1.0, 0.541, 0.235) * inner / max(all, 1e-3), all * look.w);\n" // (hud.cpp's kData)
                   "}\n";
  _prog = link_program(vs, fs);
  _size = glGetUniformLocation(_prog, "size"), _at = glGetUniformLocation(_prog, "at"), _tip = glGetUniformLocation(_prog, "tip"), _look = glGetUniformLocation(_prog, "look");
  glGenVertexArrays(1, &_vao);
}

StickLinePainter::~StickLinePainter() {
  glDeleteVertexArrays(1, &_vao);
  glDeleteProgram(_prog);
}

void StickLinePainter::draw(const std::vector<StickLine::Head> &heads, int x, int y, int w, int h, int high) {
  if (heads.empty())
    return;
  glViewport(x, high - y - h, w, h); // (what is out of it is cut off)
  glEnable(GL_BLEND);
  glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA); // (as the HUD)
  glUseProgram(_prog);
  glBindVertexArray(_vao);
  glUniform2f(_size, static_cast<float>(w), static_cast<float>(h));
  const float half = static_cast<float>(w) / 2, k = static_cast<float>(w) / 720;
  for (const StickLine::Head &a : heads) {
    glUniform4f(_at, a.at[0][0] * half, a.at[0][1] * half, a.at[2][0] * half, a.at[2][1] * half);
    glUniform2f(_tip, a.at[1][0] * half, a.at[1][1] * half);
    glUniform4f(_look, a.wide / 2 * k, (a.wide / 2 + kEdge) * k, reach(a, w), a.seen);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  }
  glBindVertexArray(0);
  glDisable(GL_BLEND);
}

std::pair<int, int> StickLinePainter::rows(const std::vector<StickLine::Head> &heads, int y, int w, int h) {
  if (heads.empty())
    return {0, 0};
  float from = 1e9f, to = -1e9f;
  for (const StickLine::Head &a : heads)
    for (const auto &p : a.at) {
      const float row = static_cast<float>(h) / 2 - p[1] * static_cast<float>(w) / 2, r = reach(a, w);
      from = std::min(from, row - r), to = std::max(to, row + r);
    }
  const int a = y + std::clamp(static_cast<int>(std::floor(from)), 0, h), b = y + std::clamp(static_cast<int>(std::ceil(to)), 0, h);
  return a < b ? std::pair(a, b) : std::pair(0, 0);
}

} // namespace fpv
