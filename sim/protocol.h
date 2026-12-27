// SPDX-License-Identifier: GPL-2.0-only
// How a simulator and fpvNOW (--sim) meet: fpvNOW listens on a Unix socket (SOCK_SEQPACKET, abstract), the simulator says
// what it is with a Hello, and fpvNOW answers with a Welcome and, with it (SCM_RIGHTS), the shared memory for the samples:
// a PciFeed (src/pci_feed.h), which the simulator writes as pci_rx does. Its want_hz is where fpvNOW listens. Either
// end is gone when the socket closes.
#pragma once
#include <cstdint>

#include "../src/pci_feed.h"

namespace sim {

inline constexpr char kSocket[] = "@fpvnow-sim"; // (@: abstract, a leading NUL)
inline constexpr char kMagic[4] = {'F', 'P', 'V', 'S'};
inline constexpr uint16_t kVersion = 1;

enum class Video : uint16_t { Analog = 0, Digital = 1 }; // what it sends; fpvNOW never guesses. (Digital: not taken yet)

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

} // namespace sim
