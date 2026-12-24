// SPDX-License-Identifier: GPL-2.0-only
// Which lines of the frame a decoder's field stands on: fpvDROID's Frame does not say, but its lines go in their own
// place (Smooth lines: the even ones, an upper field's, or the odd ones) and what is made up goes between them.
#pragma once
#include <fpvdroid/analog.h>

namespace fpv {

// In the decoder's sink, with its stats() there: is f's newest row an upper field's? The stats have the field of the
// line in hand (1: the upper one) and where that began. A row goes out a few lines after its own, and a field's last
// ones can come once the next has begun: then the line in hand is near its field's top and the row is not.
inline bool field_is_upper(const kp::DecoderStats &st, const kp::Frame &f) {
  const double line = st.line_us * 1e-6 * kp::kDecoderFs;
  const bool next = st.field0 >= 0 && line > 0 && (st.grid - st.field0) / line < f.y1 / 4.0; // (of its field: line y1 / 2 at least)
  return (st.field == 1) != next;
}

} // namespace fpv
