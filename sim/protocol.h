// SPDX-License-Identifier: GPL-2.0-only
// How a simulator and fpvNOW (--sim) meet: fpvNOW listens on a Unix socket (SOCK_SEQPACKET, abstract), the simulator says
// what it is with a Hello, and fpvNOW answers with a Welcome and, with it (SCM_RIGHTS), the shared memory for the samples:
// a PciFeed (src/pci_feed.h), which the simulator writes as pci_rx does (not for Video::Picture, below). Its want_hz is where fpvNOW listens. Either
// end is gone when the socket closes.
#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>

#include "../src/pci_feed.h"

namespace sim {

inline constexpr char kSocket[] = "@fpvnow-sim"; // (@: abstract, a leading NUL)
inline constexpr char kMagic[4] = {'F', 'P', 'V', 'S'};
inline constexpr uint16_t kVersion = 1;

enum class Video : uint16_t { Analog = 0, Digital = 1, Picture = 2 }; // what it sends; fpvNOW never guesses. (Digital: not taken yet)

struct Hello {
  char magic[4];
  uint16_t version;
  Video video;
  char name[32]; // of the game, UTF-8, ends with a NUL
};
struct Welcome {
  enum Answer : uint16_t { Yes = 0, Version = 1, NotThisVideo = 2, Busy = 3 }; // (only Yes comes with the memory)
  char magic[4];
  uint16_t version; // fpvNOW's
  uint16_t answer;
};
static_assert(sizeof(Hello) == 40 && sizeof(Welcome) == 8);

// Video::Picture: the camera's picture as it is, with no transmitter and no receiver: for a small board, whose processor has no time for those beside
// the game, nor to copy pictures. They stay in the graphics chip's memory: the simulator says with a Buffers, after the Welcome (which has no memory with it
// then) and when they change, which ones they come in (kSlots dmabufs, SCM_RIGHTS), and with a Finished that the next one is there, round and round
struct Buffers {
  static constexpr uint16_t kKind = 2;
  static constexpr uint32_t kSlots = 8; // (the display has up to three of them, for some refreshes: enough down to 24 a second)
  uint16_t kind;
  uint16_t spare;
  uint32_t set;           // counted up
  int32_t width, height;  // 720 x 576 or 480: 4:3 or 16:9, by Shape
  uint32_t format;        // Linux's name of it (drm_fourcc.h): XB24 or XR24
  uint32_t stride, offset;
  uint32_t spare2;
  uint64_t modifier;
};
static_assert(sizeof(Buffers) == 40);
struct Finished {
  static constexpr uint16_t kKind = 3;
  uint16_t kind;
  uint16_t slot;
  uint32_t set; // of the Buffers it is in
  double t_utc; // when it was finished
};
static_assert(sizeof(Finished) == 16);

// After the Welcome, from fpvNOW: the radio's channels, a message for each packet as it comes (up to 1000 a second), and
// with a receiver on UART, while the radio is not heard, ten a second that say so. None for half a second: as not heard. Messages of another
// kind or size are to be left out
struct Rc {
  static constexpr uint16_t kKind = 1;
  uint16_t kind;
  uint16_t heard;  // 0: the radio is not: what flies by it has to come down
  uint16_t ch[16]; // CRSF's: 172 .. 1811, the middle 992; roll, pitch, throttle, yaw, arm, ..
  int16_t dbm;     // the receiver's signal, its link quality in %
  uint16_t lq;
};
static_assert(sizeof(Rc) == 40);

// The other way: the camera's shape, after the Welcome and when it changes. Until there is one: 4:3. (The signal does not say it:
// PAL and NTSC carry a 16:9 picture squeezed)
struct Shape {
  static constexpr uint16_t kKind = 1;
  uint16_t kind;
  uint16_t wide; // 1: 16:9
};
static_assert(sizeof(Shape) == 4);

// ... and its sound, with every kind of video: 10 ms after 10 ms, one channel. It plays that itself: this is for the recording
struct Sound {
  static constexpr uint16_t kKind = 4;
  static constexpr uint32_t kMost = 960; // samples in one: 96000 a second
  uint16_t kind;
  uint16_t n;       // rate / 100
  uint32_t rate;    // 8000 .. 96000, in hundreds
  double t_utc;     // when the last of them is to be heard
  int16_t s[kMost]; // only the n are sent
  static constexpr size_t size(size_t n) { return 16 + 2 * n; }
};
static_assert(sizeof(Sound) == Sound::size(Sound::kMost));

} // namespace sim
