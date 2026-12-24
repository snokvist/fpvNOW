// SPDX-License-Identifier: GPL-2.0-only
// Fine lines: the lines between a field's own made up better than Smooth lines makes them, on the graphics chip.
//  - From the field alone, by NNEDI3's smallest network (third_party/nnedi3), from the 8 x 4 pixels around each: slanted
//    edges come out clean where Smooth lines, with its five directions, leaves steps.
//  - Then held against the picture before as Smooth lines holds its own (fpvDROID's deinterlace.h: reach), by the same
//    bound: without that, what stands still (an OSD's letters) flickers, every second picture being guessed anew.
//  - On noisy lines only half of the way from what Smooth lines made to it.
// Brightness alone: the colour stays as Smooth lines made it. The field's own lines are not touched.
// It takes the frames as the decoder makes them with Smooth lines on, whole or in strips (a line is redone with the strip
// after it where it needs the lines below: until then it is Smooth lines'), and so adds no waiting.
#pragma once
#include <GLES3/gl3.h>

#include <cstdint>

namespace fpv {

class FineLines {
public:
  FineLines(); // (in a current OpenGL ES 3 context, as all of it; throws if the driver does not take its shader)
  ~FineLines();
  FineLines(const FineLines &) = delete;
  FineLines &operator=(const FineLines &) = delete;

  // A frame (RGBX, width x height, all of it at px; q: each line's noise over carrier) whose lines [y0, y1) are new and
  // in the texture `to` already: its made-up lines there made anew. Those above `done` are of field `field` (counted
  // up), whose own lines are the even ones if upper; those from it on, if any, the field before's.
  void put(GLuint to, const uint8_t *px, const float *q, int width, int height, int y0, int y1, int done, uint64_t field,
           bool upper);

private:
  void size(int w, int h);
  void upload(const uint8_t *px, int y0, int y1);
  void lines(GLuint to, const uint8_t *px, const float *q, int y0, int y1);
  GLuint _tex[5] = {}; // the last two lower fields' frames, the last two upper ones', the lines' noise
  int _newest[2] = {}; // which of a kind's two is the newer
  uint64_t _field = 0; // the field in hand, its kind and how far it is in
  bool _upper = false;
  int _done = 0, _w = 0, _h = 0;
  GLuint _prog = 0, _fbo = 0;
  GLint _u_own = -1, _u_rows = -1;
};

} // namespace fpv
