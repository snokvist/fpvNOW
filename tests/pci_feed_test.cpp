// SPDX-License-Identifier: GPL-2.0-only
// The built-in card's feed (src/pci_feed.h): a bank from another process wakes the reader at once, one that came before the
// wait is not waited for, and the wait ends by itself where nobody wakes.
#include "../src/pci_feed.h"

#include <sys/mman.h>
#include <sys/wait.h>

#include <chrono>
#include <cstdio>

using namespace fpv;

static int failed = 0;
#define CHECK(x) ((x) ? void() : void((failed++, std::printf("%s:%d: %s\n", __FILE__, __LINE__, #x))))

static double waited(PciFeed &f, uint64_t at, long timeout_us) {
  const auto t = std::chrono::steady_clock::now();
  feed_wait(f, at, timeout_us);
  return std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count();
}

int main() {
  constexpr long kLong = 20'000'000; // (us: far longer than anything here takes on a busy machine)
  const int fd = memfd_create("feed", MFD_CLOEXEC);
  CHECK(fd >= 0 && ftruncate(fd, sizeof(PciFeed)) == 0);
  const auto map = [fd] { return static_cast<PciFeed *>(mmap(nullptr, sizeof(PciFeed), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0)); };
  PciFeed &f = *map();

  const auto writes = [&](bool wakes) { // another process with a mapping of its own, as pci_rx: a bank after 0.1 s
    const pid_t p = fork();
    if (p == 0) {
      PciFeed &g = *map();
      usleep(100'000);
      g.put.fetch_add(1, std::memory_order_release);
      if (wakes)
        feed_wake(g);
      _exit(0);
    }
    return p;
  };
  uint64_t at = f.put;
  pid_t p = writes(true);
  CHECK(waited(f, at, kLong) < 10);
  waitpid(p, nullptr, 0);
  CHECK(f.put == at + 1);

  CHECK(waited(f, at, kLong) < 10); // (it is in already)

  at = f.put;
  p = writes(false); // (a pci_rx that wakes nobody: seen as the wait ends)
  int turns = 0;
  while (f.put == at && ++turns < 100'000)
    feed_wait(f, at);
  waitpid(p, nullptr, 0);
  CHECK(f.put == at + 1 && turns > 1);

  f.put = at = 0xFFFFFFFFull; // (the count's low half goes round)
  p = writes(true);
  CHECK(waited(f, at, kLong) < 10);
  waitpid(p, nullptr, 0);
  CHECK(f.put == 0x100000000ull);

  std::printf("%s\n", failed ? "FAILED" : "ok");
  return failed != 0;
}
