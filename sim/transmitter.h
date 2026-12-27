// SPDX-License-Identifier: GPL-2.0-only
// An analog video transmitter that is not there, and the air between it and a receiver's two antennas: pictures in, the
// receiver's samples out (20 MS/s, the words of src/pci_feed.h). The picture is made into real PAL or NTSC, that into FM as
// a 5.8 GHz video transmitter sends it, and noise is added to the samples: so what is seen of a weak signal is the
// decoder's own doing. Only sums: no clock, no thread, no connection (link.h has those).
#pragma once
#include <array>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

namespace sim {

struct Image { // RGBA or RGBX, row 0 at the top, rows without gaps; shown at 4:3 whatever its size (720 wide is all that PAL and NTSC carry; over some 1000 it takes longer)
  const uint8_t *px = nullptr;
  int width = 0, height = 0;
};

class Transmitter {
public:
  enum class Standard { Pal, Ntsc };
  static constexpr double kFs = 20e6;
  // next: asked at the first line of each field's picture (50 or 60 a second) for the picture as it is then, which must stay as it is until
  // the next is asked for; one without pixels: black
  Transmitter(Standard s, std::function<Image()> next);
  // The receiver's next n samples (n a multiple of 8). offset_hz: the transmitter's carrier over the receiver's centre (its
  // stream is 20 MHz wide: far off, only noise is left). cn_db: the carrier over the noise in the stream at each antenna. By this
  // decoder, with both antennas: noise is seen from about 12 dB down, sparkles from 0, and at -6 the picture is all but gone
  void make(size_t n, double offset_hz, std::array<float, 2> cn_db, uint8_t *words);

private:
  void line();                                    // the next one's video to the end of _video
  void pulse(float *v, int n, double from, double to); // sync, us from the line's start
  void picture(float *v, int n, int row);

  const bool _pal;
  const double _line_n, _fsc; // samples in a line; the colour carrier, turns a sample
  std::function<Image()> _next;
  Image _image;
  int _line = 0;                // of the frame's 625 or 525
  bool _v_minus = false;        // PAL: this line's V is turned over
  double _start = 0;            // the line's start, samples after _video's end (0 .. 1)
  double _colour = 0;           // the colour carrier at _video's end, turns
  std::vector<float> _video;    // 0 blanking, -1 sync; not sent yet from _sent on
  size_t _sent = 0;
  uint32_t _phase = 0;          // the carrier's, at 40 MS/s
  std::array<std::vector<float>, 4> _rf; // ... its samples, some at a time, with the filter's history before them
  int _had = 0;                          // ... how many, the last time
  std::vector<float> _noise;    // much of it, taken from at random places
  std::vector<float> _row, _y, _u, _v, _f, _g;
  std::vector<float> _sin, _cos; // a line of the colour carrier
  uint64_t _dice = 0x9E3779B97F4A7C15ull;
};

} // namespace sim
