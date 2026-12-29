// SPDX-License-Identifier: GPL-2.0-only
// By hand: an RTL8812BU listening for ExpressLRS as fpvNOW has it, and what comes of it. Receives only.
//   elrs_live --bus B --port P [--seconds 10] [--gain 20] [--rate-sel 1|2|3] [--stay 1: does not go along] [--log F: each packet]
//   elrs_live --card 1 ...: this computer's RTL8822CE instead (as fpvNOW: from the kernel driver and back; no Wi-Fi meanwhile)
//   ... --mhz 5806: on a video channel instead, for its banks lost and restarts
#include <time.h>

#include <chrono>
#include <memory>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>

#include "../src/decode.h"
#include "../src/pci_card.h"
#include "../src/recorder.h"
#include "../src/sound.h"
#include "../src/usb_adapters.h"

int main(int argc, char **argv) {
  fpv::Plugged at;
  double seconds = 10, gain = 20, mhz = 0;
  int rate_sel = 1;
  bool stay = false, card = false;
  std::string log;
  for (int i = 1; i + 1 < argc; i += 2) {
    const std::string k = argv[i], v = argv[i + 1];
    if (k == "--bus") at.bus = std::stoi(v);
    else if (k == "--port") at.port = v;
    else if (k == "--seconds") seconds = std::stod(v);
    else if (k == "--gain") gain = std::stod(v);
    else if (k == "--rate-sel") rate_sel = std::stoi(v);
    else if (k == "--stay") stay = v == "1";
    else if (k == "--card") card = v == "1";
    else if (k == "--log") log = v;
    else if (k == "--mhz") mhz = std::stod(v);
    else return 2;
  }
  fpv::ElrsLinks links;
  FILE *f = log.empty() ? nullptr : std::fopen(log.c_str(), "w");
  links.tap = [f](const std::vector<studio::elrs::Packet> &pk) {
    for (const auto &p : pk)
      if (f) {
        const bool full = studio::elrs::mode_for(p.rate_hz)->bytes == studio::elrs::kFullBytes;
        std::fprintf(f, "%.6f %.1f %d %04x %d %.1f ", p.t_utc, p.mhz, p.rate_hz, p.seed, p.type, static_cast<double>(p.db));
        for (int i = 0; i < (full ? studio::elrs::kFullBytes : studio::elrs::kBytes); i++)
          std::fprintf(f, "%02x", full ? p.full[i] : p.bytes[i]);
        std::fprintf(f, "\n");
      }
  };
  if (stay)
    links.wanted = 0xFFFF; // (no link's)
  try {
    fpv::Recorder rec;
    fpv::Sound sound;
    fpv::Picture pic(1, true, rec, sound);
    std::unique_ptr<fpv::PciCard> own;
    if (card) {
      if (fpv::PciCard::find().empty())
        return std::fprintf(stderr, "no RTL8822CE, or not all it needs is beside this program\n"), 1;
      own = std::make_unique<fpv::PciCard>(fpv::PciCard::find());
      own->want(true);
      for (int k = 0; k < 300 && !own->on(); k++)
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
      if (!own->on())
        return std::fprintf(stderr, "the card did not start: %s\n", own->words().c_str()), 1;
    }
    const auto ap = own ? own->open(0, gain, kp::PictureOpts{}, pic) : std::make_unique<fpv::Adapter>(0, wsdr::kPid8812bu, &at, 0, true, gain, kp::PictureOpts{}, pic);
    fpv::Adapter &a = *ap;
    mhz > 0 ? a.tune(mhz * 1e6) : a.listen_elrs(&links, rate_sel);
    std::printf("listening\n"), std::fflush(stdout);
    timespec c0, c1;
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &c0);
    const auto t0 = std::chrono::steady_clock::now();
    for (int s = 1; s <= static_cast<int>(seconds); s++) {
      std::this_thread::sleep_until(t0 + std::chrono::seconds(s));
      std::printf("%2d s: %d channels, follows %d;", s, links.channels(), links.followed.load());
      for (const auto &l : links.list())
        std::printf(" %04x %d Hz seen %d%% %.0f dB%s", l.id, l.rate, l.seen, static_cast<double>(l.db), l.lost ? " lost" : "");
      std::printf("\n"), std::fflush(stdout);
    }
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &c1);
    std::printf("%s; %llu banks lost; %.0f %% of a core\n", a.status().c_str(), static_cast<unsigned long long>(a.lost_banks()), 100 * (static_cast<double>(c1.tv_sec - c0.tv_sec) + static_cast<double>(c1.tv_nsec - c0.tv_nsec) * 1e-9) / seconds);
  } catch (const std::exception &e) {
    return std::fprintf(stderr, "%s\n", e.what()), 1;
  }
  if (f)
    std::fclose(f);
}
