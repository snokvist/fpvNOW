// SPDX-License-Identifier: GPL-2.0-only
// Offline: AicTuner with a stand-in for the chip, which does each tune at its sample, or not: 20000 tunes with an 8 ms hop, told 30 ms ahead
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <random>
#include <utility>

#include "../src/aic_tuner.h"

#define CHECK(x) ((x) ? void() : (std::printf("%s:%d: %s\n", __FILE__, __LINE__, #x), std::exit(1)))

struct Chip {
  using Block = wsdr::Aic8800Rx::Block;
  struct Later {
    uint64_t at; // here the new frequency is there
    int mhz;
  };
  std::deque<Later> later;
  std::mt19937 rng{1};
  double refuses = 0, waits = 0; // shares: not told whole, or in somebody's frame
  uint64_t sample = 0;
  int mhz = 2442, at_once = 0;
  bool deaf = false; // the next hop_now() is lost, and what waits is done all the same: its digits came while the chip tuned
  bool share(double of) { return std::uniform_real_distribution<>(0, 1)(rng) < of; }
  bool hop_at(uint64_t by, double m) {
    if (later.size() >= 8)
      return false;
    if (!share(refuses))
      later.push_back({std::max(by - 940 + (share(waits) ? rng() % 20000 : 0), sample + 90000), static_cast<int>(m)});
    return true;
  }
  bool hop_now(double m) {
    at_once++;
    if (std::exchange(deaf, false))
      return true;
    later.clear();
    if (!share(refuses))
      later.push_back({sample + 90000, static_cast<int>(m)});
    return true;
  }
  Block next() { // (the hole: 0.17 ms before the new frequency)
    if (!later.empty() && later[0].at <= sample + 3400)
      sample = std::max(sample, later[0].at), mhz = later[0].mhz, later.pop_front();
    Block b;
    b.sample = sample, b.mhz = static_cast<uint32_t>(mhz);
    if (!later.empty() && later[0].at < sample + b.samples + 3400)
      b.samples = static_cast<uint32_t>(later[0].at - 3400 - sample);
    sample += b.samples;
    return b;
  }
};

static void hops(double refuses, double waits) {
  Chip chip;
  chip.refuses = refuses, chip.waits = waits;
  fpv::AicTunerOf<Chip> tuner(chip, true);
  constexpr uint64_t kHop = 160000, kFirst = 2000000;
  constexpr int kHops = 20000;
  const auto where = [](long k) { return 2407 + static_cast<int>(k * 7 % 13) * 5; }; // (never twice the same in a row)
  long asked = 0, right = 0, all = 0;
  while (asked < kHops) {
    const auto b = chip.next();
    tuner.block(b);
    if (const uint64_t middle = b.sample + b.samples / 2; middle > kFirst)
      all++, right += static_cast<int>(b.mhz) == where(static_cast<long>((middle - kFirst) / kHop));
    for (; asked < kHops && kFirst + static_cast<uint64_t>(asked) * kHop < chip.sample + 600000; asked++)
      tuner.add({kFirst + static_cast<uint64_t>(asked) * kHop, where(asked)});
  }
  const double share = static_cast<double>(right) / static_cast<double>(all);
  std::printf("refused %.0f %%, in a frame %.0f %%: %ld of %ld blocks where they have to be, %zu done, %u missed, %u not told, %d at once\n", 100 * refuses, 100 * waits, right, all, tuner.lates.size(), tuner.missed, tuner.untold, chip.at_once);
  CHECK(!tuner.untold && chip.at_once == 0); // (another is always due: nothing at once, which would drop it)
  CHECK(share > 1 - refuses - 0.02 && tuner.lates.size() + tuner.missed >= kHops - 5 && tuner.missed >= 0.8 * refuses * kHops && tuner.missed <= 1.2 * refuses * kHops);
  for (const double h : tuner.holes)
    CHECK(h > 0.16 && h < 0.18);
}

int main() {
  hops(0, 0), hops(0.02, 0), hops(0, 0.03), hops(0.02, 0.03);
  // One alone, which the chip refuses: again, until it is done; and one at once the same
  for (const bool at_once : {false, true}) {
    Chip chip;
    fpv::AicTunerOf<Chip> tuner(chip);
    for (int i = 0; i < 20; i++)
      tuner.block(chip.next());
    chip.refuses = 1;
    tuner.add({at_once ? 0 : chip.sample + 300000, 2462});
    for (int i = 0; i < 40; i++)
      tuner.block(chip.next());
    CHECK(chip.mhz == 2442 && chip.at_once >= 2);
    chip.refuses = 0;
    for (int i = 0; i < 20; i++)
      tuner.block(chip.next());
    const int n = chip.at_once;
    for (int i = 0; i < 100; i++)
      tuner.block(chip.next());
    CHECK(chip.mhz == 2462 && chip.at_once == n);
  }
  // The link is lost while a tune away waits, and the word to go home is: there in the end, and told no more then
  {
    Chip chip;
    fpv::AicTunerOf<Chip> tuner(chip);
    for (int i = 0; i < 20; i++)
      tuner.block(chip.next());
    tuner.add({chip.sample + 200000, 2462});
    chip.deaf = true, tuner.add({0, 2442});
    bool away = false;
    for (int i = 0; i < 60; i++)
      tuner.block(chip.next()), away = away || chip.mhz == 2462;
    const int n = chip.at_once;
    for (int i = 0; i < 100; i++)
      tuner.block(chip.next());
    CHECK(away && chip.mhz == 2442 && n == 2 && chip.at_once == n);
  }
  // By the numbers of a stream before this one: not done
  Chip chip;
  chip.sample = 40000000;
  fpv::AicTunerOf<Chip> tuner(chip);
  tuner.block(chip.next());
  tuner.add({1000, 2407}), tuner.add({9000000000, 2407});
  CHECK(chip.later.empty());
  std::puts("ok");
}
