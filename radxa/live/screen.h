// SPDX-License-Identifier: GPL-2.0-only
// The board's screen without a desktop: Linux's display interface (KMS, atomic) through libdrm. One layer of the display chip shows
// the decoder's picture, R G B X as it is drawn, and scales it to the screen by itself: no GPU, and no copy but the one into the
// buffer. Four buffers: on the screen, given to the chip for the next refresh, ready after that, and drawn into.
#pragma once

#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <xf86drm.h>
#include <xf86drmMode.h>

class Screen {
public:
  struct Shown { // since the last call of shown()
    uint64_t pictures = 0, replaced = 0;  // replaced: a newer one was ready before the refresh came
    std::vector<float> newest_ms, oldest_ms; // of each picture as its refresh began: its last line's age, and its first one's
  };

  explicit Screen(const char *card = "/dev/dri/card0"); // throws std::runtime_error: no screen, or another program has it
  ~Screen();
  Screen(const Screen &) = delete;
  Screen &operator=(const Screen &) = delete;

  // The mode, by itself for whatever screen is there: of its sizes the largest up to 1920x1080, in the shape of the one it prefers,
  // and of that size the highest rate that the board can give (each is tried, from the highest down). `hz`: the rate nearest to it
  // instead. And a picture of width x height in the middle, `aspect` wide for its height. Where only the picture changes the mode
  // stays, and the screen does not go dark. Not while a picture is drawn.
  void set(int width, int height, double aspect, double hz = 0);
  std::string mode() const;

  uint8_t *back() { return _buf[_draw].map; } // where to draw: rows of stride() bytes. Slow to read from
  size_t stride() const { return _buf[_draw].pitch; }
  // back() is a whole picture, with its first and its last line taken at those times (steady clock, s): to the screen at the next
  // refresh, in place of one that still waits. back() is another buffer then.
  void show(double t_first, double t_last);
  Shown shown();
  bool shot(const char *path); // what the screen shows, before the scaling, as a .ppm

private:
  struct Buffer {
    uint32_t handle = 0, fb = 0, pitch = 0;
    size_t size = 0;
    uint8_t *map = nullptr;
    double t_first = 0, t_last = 0;
  };
  int _fd = -1, _wake[2] = {-1, -1};
  uint32_t _connector = 0, _crtc = 0, _plane = 0, _fb_id = 0; // _fb_id: the layer's property
  int _pipe = 0, _w = 0, _h = 0;
  drmModeModeInfo _mode{};
  std::vector<drmModeModeInfo> _modes;
  static constexpr int kBuffers = 4;
  Buffer _buf[kBuffers];
  std::mutex _m; // from here on: show()'s caller, and the thread that hears of the refreshes
  int _draw = 0, _wait = -1, _next = -1, _on = -1; // buffers: drawn into; ready; given to the chip; on the screen
  Shown _shown;
  std::thread _events;

  uint32_t prop(uint32_t object, uint32_t type, const char *name, uint64_t *value = nullptr) const;
  void add(drmModeAtomicReq *r, uint32_t object, uint32_t type, const char *name, uint64_t value) const;
  bool commit(const drmModeModeInfo &m, uint32_t fb, double aspect, bool test) const;
  void free_buffers(Buffer *b);
  void flip(); // _m held
  void flipped(double t);
  void listen();
  void stop();
};
