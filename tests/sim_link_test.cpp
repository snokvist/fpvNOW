// SPDX-License-Identifier: GPL-2.0-only
// A simulator and fpvNOW's end of it (sim/link.h, src/sim_card.h), in real time through the real decoder: noise with nobody there,
// a picture once it is, noise again on another channel, when it stands still and when it has gone, a picture when it comes back; and
// who is turned away.
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <functional>
#include <optional>
#include <thread>
#include <utility>

#include "../sim/link.h"
#include "../src/decode.h"
#include "../src/recorder.h"
#include "../src/sim_card.h"
#include "../src/sound.h"

static std::atomic<int> put_on = 0; // the computer's clock, by so many seconds (as after a sleep)
extern "C" int clock_gettime(clockid_t c, timespec *t) noexcept {
  const long r = syscall(SYS_clock_gettime, c, t);
  if (c == CLOCK_REALTIME)
    t->tv_sec += put_on;
  return static_cast<int>(r);
}

static int failed = 0;
#define CHECK(x) ((x) ? void() : void((failed++, std::printf("%s:%d: %s\n", __FILE__, __LINE__, #x))))

static bool within(double s, const std::function<bool()> &f) { // (long ones: a busy machine)
  const double end = fpv::steady_s() + s;
  while (!f()) {
    if (fpv::steady_s() > end)
      return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return true;
}

// A Hello of our own: the answer; -1: none
static int greet(const std::string &name, uint16_t version, sim::Video video, size_t bytes = sizeof(sim::Hello)) {
  const int s = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
  sockaddr_un a{};
  a.sun_family = AF_UNIX;
  std::memcpy(a.sun_path + 1, name.data() + 1, name.size() - 1);
  sim::Hello h{{'F', 'P', 'V', 'S'}, version, video, "Test"};
  sim::Welcome w{};
  const bool ok = connect(s, reinterpret_cast<sockaddr *>(&a), static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + name.size())) == 0 && send(s, &h, bytes, MSG_NOSIGNAL) > 0 && recv(s, &w, sizeof w, 0) == sizeof w;
  close(s);
  return ok ? w.answer : -1;
}

// The computer's own card, which was still being taken from Wi-Fi when Sim was picked
struct RealCard : fpv::Card {
  RealCard() : Card("Card", "C", "") {}
  bool taken = false; // ... and is now, just so
  int back = 0;
  bool on() const override { return taken; }
  std::unique_ptr<fpv::Adapter> open(int, double, const kp::PictureOpts &, fpv::Picture &) override { return nullptr; }
  void want(bool on) override { back += !on; }
  bool settle() override { return std::exchange(taken, false); }
  std::string words() const override { return ""; }
};

int main() {
  const std::string socket = "@fpvnow-sim-test-" + std::to_string(getpid());
  fpv::Sound sound;
  fpv::Recorder rec;
  fpv::Picture pic(1, true, rec, sound);
  fpv::SimCard card(socket);
  try {
    fpv::SimCard second(socket);
    CHECK(!"a second one on the same socket");
  } catch (const std::exception &) {
  }
  const auto rx = card.open(0, 20, {.comb = true, .smooth_lines = true}, pic);
  rx->tune(5806e6);
  const auto locked = [&] { return !rx->stats().acquiring && rx->stats().lock_recent > 0.9f; };

  std::this_thread::sleep_for(std::chrono::milliseconds(300));
  CHECK(!locked() && !card.words().empty() && rx->status().find("level -1") != std::string::npos); // (it hears its noise)

  CHECK(greet(socket, 99, sim::Video::Analog) == sim::Welcome::Version);
  CHECK(greet(socket, sim::kVersion, sim::Video::Digital) == sim::Welcome::NotThisVideo);
  CHECK(within(5, [&] { return card.words().find("digital") != std::string::npos; })); // (the answer comes before the words)
  CHECK(greet(socket, sim::kVersion, sim::Video::Analog, 7) == -1);

  std::optional<sim::Link> game;
  game.emplace("Game", sim::Transmitter::Standard::Pal, 5806e6, socket);
  const std::vector<uint8_t> grey(720 * 576 * 4, 128);
  game->picture(grey.data(), 720, 576);
  CHECK(within(20, locked));
  CHECK(card.words().empty() && card.game() == "Game" && game->connected() && game->problem().empty());
  CHECK(std::string(rx->stats().std_name) == "PAL");
  fpv::Field f;
  CHECK(within(20, [&] { return pic.take(f) && f.width == 720 && f.height == 576 && std::abs(f.px[(300 * 720 + 360) * 4 + 1] - 128) < 12; }));
  CHECK(std::abs(fpv::now_s() - f.t_last) < 1); // (the capture times are now's)
  CHECK(greet(socket, sim::kVersion, sim::Video::Analog) == sim::Welcome::Busy);
  CHECK(card.words().empty());

  rx->tune(5880e6); // (R7: nobody there)
  CHECK(within(20, [&] { return rx->status().find("centre 5885") != std::string::npos; }));
  std::this_thread::sleep_for(std::chrono::milliseconds(500));
  CHECK(!locked());
  game->channel(5880e6);
  CHECK(within(20, locked));
  for (int by : {3600, 0}) { // (the clock is set: still a picture, of that time)
    put_on = by;
    CHECK(within(20, [&] { return pic.take(f) && std::abs(fpv::now_s() - f.t_last) < 1; }));
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    CHECK(card.words().empty() && within(20, locked));
  }
  game->signal(-40, -40); // (out of reach: given up after five seconds of snow at most)
  CHECK(within(30, [&] { return !locked(); }));
  game->signal(40, -40); // (one antenna)
  CHECK(within(20, locked));

  { // the radio's sticks, to the game: each, at once; lost by a word or by silence
    CHECK(!game->sticks().heard && !game->sticks().armed);
    fpv::RcChannels c{true, {}, -71, 96};
    c.ch.fill(992), c.ch[0] = 1811, c.ch[2] = 172, c.ch[4] = 1792;
    const uint64_t before = game->stick_packets();
    int slow = 0;
    for (int k = 0; k < 200; k++) {
      const double t = fpv::steady_s();
      const uint64_t n = game->stick_packets();
      card.sticks(c);
      while (game->stick_packets() == n && fpv::steady_s() - t < 0.5)
        std::this_thread::sleep_for(std::chrono::microseconds(100));
      slow += fpv::steady_s() - t > 0.003;
    }
    const sim::Sticks s = game->sticks();
    CHECK(game->stick_packets() == before + 200 && slow < 60);
    CHECK(s.heard && s.armed && s.ch[0] == 1 && s.ch[2] == -1 && std::abs(s.ch[1]) < 0.001f && s.dbm == -71 && s.lq == 96);
    { // ... and those of a moment ago
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
      c.ch[0] = 172, card.sticks(c);
      CHECK(within(5, [&] { return game->stick_packets() == before + 201; }));
      const double t = fpv::steady_s();
      CHECK(game->sticks(t).ch[0] == -1 && game->sticks(t - 0.1).ch[0] == 1 && game->sticks(t - 0.1).armed && !game->sticks(t + 1).heard && !game->sticks(t - 10).heard);
      c.ch[0] = 1811, card.sticks(c);
      CHECK(within(5, [&] { return game->stick_packets() == before + 202; }));
    }
    { // a gap in the packets shorter than half a second: armed all through it, also as seen after it
      std::this_thread::sleep_for(std::chrono::milliseconds(350));
      const uint64_t n = game->stick_packets();
      const double t = fpv::steady_s();
      card.sticks(c);
      CHECK(within(5, [&] { return game->stick_packets() == n + 1; }));
      CHECK(game->sticks(t - 0.01).heard && game->sticks(t - 0.01).armed && game->sticks(t - 0.2).armed);
    }
    card.sticks({});
    CHECK(within(5, [&] { return !game->sticks().heard; }) && !game->sticks().armed && game->sticks().ch[0] == 1);
    c.ch[4] = 191, card.sticks(c);
    CHECK(within(5, [&] { return game->sticks().heard; }) && !game->sticks().armed);
    std::this_thread::sleep_for(std::chrono::milliseconds(600));
    CHECK(!game->sticks().heard);
    card.sticks(c); // (the last game's are not the next one's)
  }

  CHECK(!card.wide());
  game->wide(true);
  CHECK(within(5, [&] { return card.wide(); }));

  game.reset();
  card.sticks({}); // (nobody there)
  CHECK(within(20, [&] { return !card.words().empty() && !locked(); }));
  game.emplace("Game", sim::Transmitter::Standard::Ntsc, 5880e6, socket);
  CHECK(within(20, [&] { return locked() && std::string(rx->stats().std_name) == "NTSC"; }));
  CHECK(!game->sticks().heard && !card.wide());
  for (int k = 0; k < 5; k++) { // one that goes and is back at once (PAL or NTSC, picked in the game) is not told that there is another
    game.reset();
    game.emplace("Game", k % 2 ? sim::Transmitter::Standard::Ntsc : sim::Transmitter::Standard::Pal, 5880e6, socket);
    const double t = fpv::steady_s();
    CHECK(within(5, [&] { return game->connected() || !game->problem().empty(); }) && game->problem().empty() && fpv::steady_s() - t < 0.3);
  }

  { // one that listens and never answers: its queue fills, and the simulator still ends
    const std::string dead = socket + "-dead";
    const int s = ::socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    sockaddr_un a{};
    a.sun_family = AF_UNIX;
    std::memcpy(a.sun_path + 1, dead.data() + 1, dead.size() - 1);
    CHECK(bind(s, reinterpret_cast<sockaddr *>(&a), static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + dead.size())) == 0 && listen(s, 0) == 0);
    std::optional<sim::Link> waits;
    waits.emplace("Waits", sim::Transmitter::Standard::Pal, 5806e6, dead);
    std::this_thread::sleep_for(std::chrono::seconds(4));
    const double t = fpv::steady_s();
    waits.reset();
    CHECK(fpv::steady_s() - t < 3);
    close(s);
  }
  { // the real card goes back to Wi-Fi once it can
    RealCard real;
    fpv::SimCard sim(socket + "-card", &real);
    CHECK(!sim.settle() && real.back == 0);
    real.taken = true;
    CHECK(!sim.settle() && real.back == 1 && !sim.settle() && real.back == 1);
  }
  std::printf("%s; %llu banks lost, the simulator fell behind %llu times\n", failed ? "FAILED" : "ok", static_cast<unsigned long long>(rx->lost_banks()), static_cast<unsigned long long>(game->late()));
  return failed != 0;
}
