// SPDX-License-Identifier: GPL-2.0-only
// fpvNOW: a low-latency FPV viewer. One or two adapters on an analog transmitter (analog.h) or a waybeam-now camera
// (digital.h), the picture in a window, and how long each took from the adapter to the screen. This: the options, and the
// one or the other, as the menu has it.
//   fpvnow [--mhz 5806] [--adapters 1|2] [--gain 20] [--vsync] [--window] [--menu channel|view|picture|signal|elrs|camera] [--scan] [--seconds S] [--log FILE.csv] [--sim]
#include <algorithm>
#include <atomic>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <optional>
#include <string>

#include <sys/prctl.h>

#include "analog.h"
#include "board_clocks.h"
#include "card.h"
#include "decode.h"
#include "digital.h"
#include "elrs_view.h"
#include "link_process.h"
#include "game_process.h"
#include "recorder.h"
#include "settings.h"
#include "sim_card.h"
#include "sound.h"
#include "stick_nav.h"
#include "uart_sticks.h"
#include "window.h"
#include "../sim/protocol.h"

namespace {

std::atomic<bool> g_stop{false};

// A source that could not run: why, with the menu there (for the sticks of a receiver on UART, too) to switch to the other or
// quit; for 2 s, then it is tried again
void hold(fpv::Window &win, const fpv::Settings &s, fpv::UartSticks &uart, const std::string &why) {
  fpv::MenuActions actions;
  actions.quit = [] { g_stop = true; };
  fpv::Overlay o;
  o.status = o.menu.detail = why, o.menu.headline = "No video";
  const int mode = s.mode();
  const double end = fpv::steady_s() + 2;
  win.run(actions, -1, [](fpv::Field &) { return false; }, [&] { return g_stop || s.mode() != mode || fpv::steady_s() > end; }, [](const fpv::Shown &) {}, [&] {
    uart.set(s.uart, s.stick_link == 0);
    const fpv::UartSticks::State u = uart.look(fpv::boot_s());
    o.nav = u.nav, o.menu.stick_wait = u.wait;
    o.menu.elrs_tab = s.uart, o.menu.elrs_note = u.words, o.menu.sim_note = why, o.menu.stick_hold = fpv::StickNav::kLandedS; // (its tab stays)
    return o;
  });
}

} // namespace

int main(int argc, char **argv) {
  prctl(PR_SET_NAME, "fpvnow"); // (fpvnow-v3 too, release/fpvnow.sh: the installer looks for a running one by this name)
  // The settings as the menu left them; the options below change them for this run (and they are kept if the menu
  // then sets anything)
  fpv::Settings s = fpv::Settings::load();
  const bool digital = s.digital;
  fpv::AnalogOptions analog;
  double seconds = 0;
  bool fullscreen = true, sim = false;
  std::string menu_tab, log, video_in;
  for (int i = 1; i < argc; i++) {
    const std::string a = argv[i];
    const auto next = [&]() -> const char * {
      if (i + 1 >= argc) {
        std::fprintf(stderr, "%s needs a value\n", a.c_str());
        std::exit(2);
      }
      return argv[++i];
    };
    if (a == "--mhz") analog.mhz = std::atof(next()), s.digital = false;
    else if (a == "--adapters") analog.adapters = std::max(1, std::atoi(next()));
    else if (a == "--gain") s.gain_db = std::atoi(next()), s.gain_auto = false;
    else if (a == "--seconds") seconds = std::atof(next());
    else if (a == "--log") log = next();
    else if (a == "--replay") analog.replay.push_back(next()), s.digital = false;
    else if (a == "--sim") sim = true; // a simulator in place of the receivers (sim_card.h)
    else if (a == "--video-in") video_in = next(), s.digital = true; // digital: H.265 over RTP, from a socket (h265.h)
    else if (a == "--camera") { // digital, live: a waybeam-now camera, its link id (hex) and Wi-Fi channel
      unsigned id = 0;
      const int n = std::sscanf(next(), "%4x@%d", &id, &s.camera_channel), c = s.camera_channel;
      if (n != 2 || id == 0 || id > 0xffff || std::count(std::begin(fpv::kCameraChannels), std::end(fpv::kCameraChannels), c) == 0) {
        std::fprintf(stderr, "--camera wants ID@CHANNEL, as 5742@36\n");
        return 2;
      }
      if (static_cast<int>(id) != s.camera_id) // (else: at the width it was last on)
        s.camera_width = 20;
      s.camera_id = static_cast<int>(id), s.digital = true;
    }
    else if (a == "--view-only") s.retransmit = false; // ... nothing is sent
    else if (a == "--tx-qdb") { // ... the transmit power, in quarter dB under the adapter's own
      if (std::sscanf(next(), "%d", &s.tx_qdb) != 1 || s.tx_qdb < -127 || s.tx_qdb > 0) {
        std::fprintf(stderr, "--tx-qdb wants -127..0\n");
        return 2;
      }
    }
    else if (a == "--vsync") s.vsync = true;
    else if (a == "--window") fullscreen = false;
    else if (a == "--scan") analog.scan = true, s.digital = false; // start with a scan
    else if (a == "--menu") { // start with the menu open on a tab
      menu_tab = next();
    }
    else {
      std::fprintf(stderr, "usage: fpvnow [--mhz 5806] [--adapters 1|2] [--gain 20] [--vsync] [--window] [--menu channel|view|picture|signal|elrs|camera] [--scan] [--seconds S] [--log FILE.csv] [--replay PREFIX]... [--sim] [--camera ID@CHANNEL [--view-only] [--tx-qdb -127..0]] [--video-in @NAME]\n");
      return 2;
    }
  }
  for (int sig : {SIGINT, SIGTERM, SIGHUP, SIGQUIT}) // (an end as any: the card back to Wi-Fi first)
    std::signal(sig, [](int) { g_stop = true; });
  // A write to a closed connection (the X server gone mid-draw): an error, not the end, so that the cleanup runs. A
  // handler rather than SIG_IGN: the scripts it starts get the default back
  std::signal(SIGPIPE, [](int) {});
  std::signal(SIGCHLD, SIG_DFL); // (one that starts it may have it ignored: its children would then end unseen)
  if (sim && analog.replay.empty()) // (--mhz is for the simulator then: the real mode stays as it was)
    s.digital = digital, s.set_mode(2);
  if (analog.mhz > 0) { // (on its channel, if it is one)
    if (const fpv::Channel *ch = fpv::channel_at(static_cast<int>(std::lround(analog.mhz)), s.band))
      s.band = ch->band;
    s.channel_mhz = static_cast<int>(std::lround(analog.mhz));
  }
  try {
    fpv::Window win(s, fullscreen);
    if (const std::string &t = menu_tab; !t.empty()) // (each mode has its own tabs: Menu::show)
      win.show_menu(t == "view" ? 1 : s.simulator ? 0 : t == "elrs" ? 4 : s.digital ? (t == "signal" ? 2 : t == "camera" ? 3 : 0) : t == "picture" ? 2 : t == "signal" ? 3 : 0);
    std::fprintf(stderr, "window: %s\n", win.describe().c_str());
    // (for as long as fpvNOW runs: their ends can wait, on a sound server that hangs or a slow disk; and made before
    // this thread has its priority: theirs is an ordinary one)
    fpv::Sound sound;
    fpv::Recorder recorder;
    fpv::UartSticks uart; // (it goes on listening over a switch)
    fpv::Air air;         // (what was known over the air stays known: armed during a switch, the menu closes once the radio is heard)
    const std::unique_ptr<fpv::Card> card = fpv::find_card(); // (kept over a switch between analog and digital; at the end back to Wi-Fi)
    std::string said;
    for (;;) { // analog, digital or the simulator, and another when the menu switches
      const int mode = s.mode();
      const bool digital = mode == 1, trial = !analog.replay.empty() || !video_in.empty() || seconds > 0;
      analog.sim = mode == 2;
      const bool lent = mode == 0 && card && !card->elrs_in_analog() && s.card == fpv::Job::Elrs; // (it has the picture there, and ExpressLRS again after it)
      if (lent)
        s.card = fpv::Job::Picture;
      using Clock = fpv::BoardClocks;
      const bool board = !win.desktop(); // (no time for a signal beside the game, and its clocks are ours to hold)
      const fpv::BoardClocks clocks(!board ? std::vector<Clock::Part>{} : mode == 2 ? std::vector{Clock::Graphics, Clock::Processor} : digital ? std::vector{Clock::Processor, Clock::Memory, Clock::VideoDecoder} : std::vector<Clock::Part>{}); // (Analog keeps them busy by itself)
      const auto simulator = [&]() -> std::string { // (its socket is there only while it is on; the receiver's sticks go to it)
        const auto card_listens = [&](bool on) {
          if (card)
            card->settle(), card->want(on); // (the first: it may just have come from Wi-Fi, and would not go back)
        };
        std::optional<fpv::SimCard> game;
        try {
          game.emplace(sim::kSocket, board);
        } catch (const std::exception &e) {
          card_listens(false);
          return e.what();
        }
        card_listens(s.card == fpv::Job::Elrs);
        const struct Passing { // (ends before `game` does, whatever happens)
          fpv::UartSticks &u;
          ~Passing() { u.pass_on({}); }
        } passing{uart};
        uart.pass_on([&](const fpv::RcChannels &c) { game->sticks(c); });
        fpv::AnalogOptions with = analog;
        with.sticks = [&](const fpv::RcChannels &c) { game->sticks(c); }, with.own = card.get();
        std::optional<fpv::GameProcess> ours; // (ends first)
        if (const std::string p = fpv::GameProcess::installed(); !p.empty())
          ours.emplace(p, [&] { return !game->game().empty(); }, [&](std::string w) { game->waits(std::move(w)); }, 5, board);
        return fpv::run_analog(win, s, sound, recorder, &*game, uart, air, with, seconds, log, g_stop);
      };
      const std::string why = mode == 2 ? simulator() : digital ? fpv::run_digital(win, s, sound, recorder, card.get(), uart, air, video_in, analog.adapters, seconds, log, g_stop) : fpv::run_analog(win, s, sound, recorder, card.get(), uart, air, analog, seconds, log, g_stop);
      if (lent && s.card == fpv::Job::Picture)
        s.card = fpv::Job::Elrs;
      if (!why.empty() && why != said)
        std::fprintf(stderr, "%s: %s\n", mode == 2 ? "simulator" : digital ? "digital" : "analog", why.c_str());
      said = why;
      if (g_stop || win.closed() || (s.mode() == mode && (trial || why.empty())))
        return why.empty() ? 0 : 1;
      if (!why.empty() && s.mode() == mode) // (switched meanwhile: the other one starts at once)
        hold(win, s, uart, why);
      if (g_stop || win.closed())
        return 1;
      analog.mhz = 0; // (the settings have it, and what the menu makes of it)
      if (s.mode() != mode)
        analog.scan = false, analog.replay.clear(), video_in.clear(), log.clear(); // (as the menu has it from here on)
    }
  } catch (const std::exception &e) {
    std::fprintf(stderr, "window: %s\n", e.what());
    return 1;
  }
}
