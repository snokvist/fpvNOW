// SPDX-License-Identifier: GPL-2.0-only
// By hand: an RTL8812BU listening for ExpressLRS as fpvNOW has it, and what comes of it. Receives only.
//   elrs_live --bus B --port P [--seconds 10] [--gain 20] [--pid c812] [--log F: each packet]
//   elrs_live --card 1 ...: this computer's own card instead (as fpvNOW: from the kernel driver and back; no Wi-Fi meanwhile)
//   elrs_live --pid 0616 (as root): an MT7922 without the kernel module, after waybeam-sdr's mediatek/tools/vfio.sh up
//   ... --switch 6 [--hold MS]: between ELRS and a picture's channel (--mhz, else 5806) and back, so many times: how long each takes
//   ... --scan 1: the picture channels on the air
//   ... --mhz 5806: on a video channel instead, for its banks lost and restarts, and how good the picture is without ELRS before it (--switch: after)
#include <time.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <csignal>
#include <memory>
#include <mutex>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include "../src/decode.h"
#include "../src/card.h"
#include "../src/recorder.h"
#include "../src/sound.h"
#include "../src/usb_adapters.h"

static volatile std::sig_atomic_t ended = 0;

int main(int argc, char **argv) {
  fpv::Plugged at{};
  at.bus = -1; // (without --bus and --port: the first one there is)
  double seconds = 10, gain = 20, mhz = 0;
  int turns = 0, hold = 700;
  uint16_t pid = wsdr::kPid8812bu;
  bool card = false, scan = false;
  std::string log;
  for (int i = 1; i + 1 < argc; i += 2) {
    const std::string k = argv[i], v = argv[i + 1];
    if (k == "--bus") at.bus = std::stoi(v);
    else if (k == "--port") at.port = v;
    else if (k == "--seconds") seconds = std::stod(v);
    else if (k == "--gain") gain = std::stod(v);
    else if (k == "--scan") scan = v == "1";
    else if (k == "--pid") pid = static_cast<uint16_t>(std::stoi(v, nullptr, 16));
    else if (k == "--card") card = v == "1";
    else if (k == "--log") log = v;
    else if (k == "--hold") hold = std::stoi(v);
    else if (k == "--switch") turns = std::stoi(v);
    else if (k == "--mhz") mhz = std::stod(v);
    else return 2;
  }
  fpv::ElrsLinks links;
  FILE *f = log.empty() ? nullptr : std::fopen(log.c_str(), "w");
  std::atomic<unsigned> heard{0};
  links.tap = [f, &heard](const std::vector<studio::elrs::Packet> &pk) {
    heard += static_cast<unsigned>(pk.size());
    for (const auto &p : pk)
      if (f) {
        const bool full = studio::elrs::mode_for(p.rate_hz)->bytes == studio::elrs::kFullBytes;
        std::fprintf(f, "%.6f %.1f %d %04x %d %.1f ", p.t_utc, p.mhz, p.rate_hz, p.seed, p.type, static_cast<double>(p.db));
        for (int i = 0; i < (full ? studio::elrs::kFullBytes : studio::elrs::kBytes); i++)
          std::fprintf(f, "%02x", full ? p.full[i] : p.bytes[i]);
        std::fprintf(f, "\n");
      }
  };
  // What a simulator gets (ElrsLinks::channels_to): how many, and how long after the packet's last chirp. (One batch at a time: the tap comes first)
  std::mutex late_m;
  std::vector<double> late;
  std::vector<studio::elrs::Packet> batch;
  fpv::Channels last{};
  const auto log_packets = links.tap;
  links.tap = [&](const std::vector<studio::elrs::Packet> &pk) { log_packets(pk), batch = pk; };
  links.channels_to = [&](const fpv::RcChannels &c) {
    const std::lock_guard<std::mutex> l(late_m);
    late.push_back(fpv::now_s() - batch.back().t_utc - batch.back().dur_us * 1e-6), last = c.ch;
  };
  std::signal(SIGINT, [](int) { ended = 1; }); // (else a card would stay in SDR mode, without Wi-Fi)
  std::signal(SIGTERM, [](int) { ended = 1; });
  try {
    fpv::Recorder rec;
    fpv::Sound sound;
    fpv::Picture pic(1, true, rec, sound);
    std::unique_ptr<fpv::Card> own;
    if (card) {
      if (own = fpv::find_card(); !own)
        return std::fprintf(stderr, "no card fpvNOW knows, or not all it needs is beside this program\n"), 1;
      own->want(true);
      for (int k = 0; k < 900 && !own->settle() && !own->on(); k++)
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
      if (!own->on())
        return std::fprintf(stderr, "the card did not start: %s\n", own->words().c_str()), 1;
    }
    const auto ap = own ? own->open(0, gain, kp::PictureOpts{}, pic) : std::make_unique<fpv::Adapter>(0, pid, at.bus < 0 && at.port.empty() ? nullptr : &at, 0, true, gain, kp::PictureOpts{}, pic);
    fpv::Adapter &a = *ap;
    mhz > 0 && !turns ? a.tune(mhz * 1e6) : a.listen_elrs(&links);
    std::printf("listening\n"), std::fflush(stdout);
    // (from the call to the first bank decoded there; to the first packet; to going along)
    const auto wait = [](double most, const auto &there) {
      const auto t = std::chrono::steady_clock::now();
      const auto s = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count(); };
      while (!there() && s() < most)
        std::this_thread::sleep_for(std::chrono::microseconds(200));
      return s() < most ? s() * 1e3 : -1;
    };
    // (a card's 20 MHz cut the picture's edge: its dB say nothing. On a channel with nothing on it the level is the noise, more with filters too wide)
    const auto good = [&a] {
      const std::string s = a.status();
      char b[96];
      std::snprintf(b, sizeof b, "%s, sync S/N %.0f, picture %.1f dB", s.substr(s.find("level "), s.find(" dBFS") - s.find("level ") + 5).c_str(), static_cast<double>(a.stats().sync_snr), static_cast<double>(a.picture_db()));
      return std::string(b);
    };
    const auto centre = [&a] { const std::string s = a.status(); return std::stod(s.substr(s.find("centre ") + 7)); };
    if (scan) {
      a.scan();
      while (!a.scan_state().done)
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
      for (const auto &c : a.scan_state().found)
        std::printf("found %.0f MHz, %.0f dB\n", c.mhz, static_cast<double>(c.snr_db));
      return 0;
    }
    if (turns)
      std::this_thread::sleep_for(std::chrono::seconds(3));
    for (int n = 0; n < turns && !ended; n++) {
      a.tune((mhz > 0 ? mhz : 5806) * 1e6);
      const double pic_ms = wait(5, [&] { return centre() > 5000; });
      const double lock_ms = mhz > 0 ? wait(3, [&] { const auto st = a.stats(); return !st.acquiring && st.lock_recent > 0.8F; }) : 0;
      std::this_thread::sleep_for(std::chrono::milliseconds(hold));
      const std::string was = good();
      const unsigned before = heard;
      a.listen_elrs(&links);
      const double t1 = wait(5, [&] { return centre() < 3000; }), t2 = hold < 700 ? 0 : wait(5, [&] { return heard > before; }), t3 = hold < 700 ? 0 : wait(8, [&] { return links.followed >= 0; });
      if (pic_ms < 0 || t1 < 0)
        std::printf("STUCK in turn %d: %s\n", n, a.status().c_str()), std::fflush(stdout), std::raise(SIGUSR1); // (under a debugger: where)
      std::printf("to the picture %.0f ms (locked %.0f ms later; at its end %s); to ELRS %.0f ms, its first packet %.0f ms later, along with it %.0f ms after that\n", pic_ms, lock_ms, was.c_str(), t1, t2, t3), std::fflush(stdout);
      std::this_thread::sleep_for(std::chrono::milliseconds(hold));
    }
    timespec c0, c1;
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &c0);
    const auto t0 = std::chrono::steady_clock::now();
    for (int s = 1; s <= static_cast<int>(seconds) && !ended; s++) {
      std::this_thread::sleep_until(t0 + std::chrono::seconds(s));
      std::printf("%2d s: %d channels, follows %d;", s, links.channels(), links.followed.load());
      for (const auto &l : links.list())
        std::printf(" %04x %d Hz seen %d%% %.0f dB%s", l.id, l.rate, l.seen, static_cast<double>(l.db), l.lost ? " lost" : "");
      {
        const std::lock_guard<std::mutex> l(late_m);
        std::sort(late.begin(), late.end());
        if (!late.empty())
          std::printf("; handed on %zu, after %.1f ms (99 %%: %.1f), channels %d %d %d %d %d %d", late.size(), 1e3 * late[late.size() / 2], 1e3 * late[late.size() * 99 / 100], last[0], last[1], last[2], last[3], last[4], last[5]);
        late.clear();
      }
      std::printf("\n"), std::fflush(stdout);
    }
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &c1);
    std::printf("%s; %s; %llu banks lost; %.0f %% of a core\n", a.status().c_str(), good().c_str(), static_cast<unsigned long long>(a.lost_banks()), 100 * (static_cast<double>(c1.tv_sec - c0.tv_sec) + static_cast<double>(c1.tv_nsec - c0.tv_nsec) * 1e-9) / seconds);
  } catch (const std::exception &e) {
    return std::fprintf(stderr, "%s\n", e.what()), 1;
  }
  if (f)
    std::fclose(f);
}
