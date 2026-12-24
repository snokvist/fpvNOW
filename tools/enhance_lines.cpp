// SPDX-License-Identifier: GPL-2.0-only
// enhance_lines IN.fld OUT.fld [--strips]: fields as enhance_fields writes them (Smooth lines on), through Fine lines
// (src/fine_lines.h) on this computer's graphics chip, and its time a field. --strips: 64 lines at a time, as fpvNOW
// draws without Vsync.
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include "../src/fine_lines.h"
#include "headless_gl.h"

int main(int argc, char **argv) {
  if (argc < 3) return std::fprintf(stderr, "enhance_lines IN.fld OUT.fld [--strips]\n"), 2;
  const bool strips = argc > 3 && !std::strcmp(argv[3], "--strips");
  FILE *in = std::fopen(argv[1], "rb"), *out = std::fopen(argv[2], "wb");
  if (!in || !out) return std::perror("enhance_lines"), 1;
  if (!fpv::headless_gl()) return std::fprintf(stderr, "no OpenGL ES 3 without a window here\n"), 1;
  fpv::FineLines fine;
  GLuint fbo;
  glGenFramebuffers(1, &fbo);
  std::vector<double> ms;
  int32_t head[4];
  std::vector<float> q;
  std::vector<uint8_t> px;
  while (std::fread(head, sizeof head, 1, in) == 1) {
    const int w = head[0], h = head[1];
    q.resize(h), px.resize(static_cast<size_t>(w) * h * 4);
    if (std::fread(q.data(), 4, h, in) != q.size() || std::fread(px.data(), 1, px.size(), in) != px.size()) break;
    glFinish();
    const auto t = std::chrono::steady_clock::now();
    const int cut = head[2] ? 63 : 64; // (an upper field's strips end at its own last line: deinterlace.h)
    if (strips)
      for (int y = 0; y < h; y = y ? std::min(y + 64, h) : cut) fine.put(px.data(), q.data(), w, h, y, std::min(y ? y + 64 : cut, h), std::min(y ? y + 64 : cut, h), head[3], head[2]);
    else
      fine.put(px.data(), q.data(), w, h, 0, h, h, head[3], head[2]);
    glFinish();
    ms.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count());
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, fine.texture(), 0);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    std::fwrite(head, sizeof head, 1, out), std::fwrite(q.data(), 4, q.size(), out), std::fwrite(px.data(), 1, px.size(), out);
  }
  std::fclose(out);
  if (ms.empty()) return 1;
  std::sort(ms.begin(), ms.end());
  std::fprintf(stderr, "%s: %zu fields on %s, uploaded and made in %.2f ms (median; most %.2f)\n", argv[2], ms.size(),
               reinterpret_cast<const char *>(glGetString(GL_RENDERER)), ms[ms.size() / 2], ms.back());
  return glGetError() == GL_NO_ERROR ? 0 : 1;
}
