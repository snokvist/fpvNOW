// SPDX-License-Identifier: GPL-2.0-only
#include "sim_card.h"

#include <fcntl.h>
#include <linux/futex.h>
#include <poll.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <random>
#include <stdexcept>
#include <vector>

#include "../sim/protocol.h"
#include "decode.h"
#include "receiver.h"

namespace fpv {
namespace {

constexpr double kBankS = PciFeed::kBytes / 8 / PciFeed::kFs;
constexpr double kStillS = 0.02; // a simulator that gives nothing for so long stands still

// A receiver's noise, many words of it: each bank from another place on
std::vector<uint64_t> noise_words() {
  std::mt19937 r(2);
  std::normal_distribution<float> g(0, 280);
  std::vector<uint64_t> v(1 << 18);
  for (uint64_t &w : v)
    for (int c = 0; c < 4; c++)
      w |= static_cast<uint64_t>(static_cast<int>(std::clamp(std::round(g(r)), -2047.f, 2047.f)) & 0xfff) << (12 * c);
  return v;
}

// The one that is connected, and the memory it writes
struct Client {
  int sock = -1;
  PciFeed *feed = nullptr;
  sim::PictureFeed *pictures = nullptr; // (in its place)
  uint64_t at = 0;
  Client() = default;
  Client(const Client &) = delete;
  Client &operator=(const Client &) = delete;
  ~Client() { close(); }
  bool there() const { return feed || pictures; }
  void close() {
    if (pictures)
      munmap(pictures, sizeof *pictures), pictures = nullptr;
    if (feed)
      munmap(feed, sizeof *feed), feed = nullptr;
    if (sock >= 0)
      ::close(sock), sock = -1;
  }
};

bool answer(int sock, sim::Welcome::Answer a, int fd) {
  sim::Welcome w{};
  std::memcpy(w.magic, sim::kMagic, 4);
  w.version = sim::kVersion, w.answer = a;
  iovec v{&w, sizeof w};
  alignas(cmsghdr) char c[CMSG_SPACE(sizeof(int))]{};
  msghdr m{};
  m.msg_iov = &v, m.msg_iovlen = 1;
  if (fd >= 0) {
    m.msg_control = c, m.msg_controllen = sizeof c;
    cmsghdr *x = CMSG_FIRSTHDR(&m);
    x->cmsg_level = SOL_SOCKET, x->cmsg_type = SCM_RIGHTS, x->cmsg_len = CMSG_LEN(sizeof(int));
    std::memcpy(CMSG_DATA(x), &fd, sizeof fd);
  }
  return sendmsg(sock, &m, MSG_NOSIGNAL) == sizeof w;
}

} // namespace

SimCard::SimCard(const std::string &socket, bool quiet) : Card("Simulator", "SIM", ""), _quiet(quiet), _feed(new PciFeed), _sink(std::make_shared<BankSink>()) { // (not cleared: its room for banks is never touched)
  sockaddr_un a{};
  if (socket.size() < 2 || socket[0] != '@' || socket.size() >= sizeof a.sun_path)
    throw std::runtime_error("socket " + socket + ": want @name");
  a.sun_family = AF_UNIX;
  std::memcpy(a.sun_path + 1, socket.data() + 1, socket.size() - 1);
  _listen = ::socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
  if (_listen < 0 || bind(_listen, reinterpret_cast<sockaddr *>(&a), static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + socket.size())) != 0 || listen(_listen, 4) != 0) {
    const std::string why = errno == EADDRINUSE ? "another fpvNOW waits for a simulator there" : std::strerror(errno);
    if (_listen >= 0)
      ::close(_listen);
    throw std::runtime_error("socket " + socket + ": " + why);
  }
  _feed->want_hz = 5805e6;
  _thread = std::thread([this] { run(); });
}

SimCard::~SimCard() {
  _stop = true;
  _thread.join();
  ::close(_listen);
}

std::unique_ptr<Adapter> SimCard::open(int slot, double gain_db, const kp::PictureOpts &opts, Picture &pic) {
  {
    const std::lock_guard l(_sink->m); // (first: once there is an Adapter, plain pictures go where these say)
    _pic = &pic, _slot = slot;
  }
  return std::make_unique<Adapter>(slot, *_feed, _sink, gain_db, opts, pic);
}

double SimCard::plain() const { return steady_s() - _plain_at < 0.5 ? 1 / _plain_s : 0; }

// A picture of the game's as it is: the way of a decoder's, past the decoder
void SimCard::plain(const uint8_t *px, int width, int height, double t) {
  const double now = steady_s(), since = now - _plain_at.exchange(now);
  _plain_s = since < 0.5 ? _plain_s + 0.05 * (since - _plain_s) : 0.02;
  const std::lock_guard l(_sink->m);
  if (!_sink->to) // (Sim is closing)
    return;
  const kp::Frame f{.data = px, .width = width, .height = height, .y0 = 0, .y1 = height, .times = {t, t}};
  const std::vector<float> clean(static_cast<size_t>(height), 30.f);
  _pic->strips() ? _pic->strip(_slot, f, clean, false) : _pic->field(_slot, f, clean, false);
}

std::string SimCard::words() const {
  const std::lock_guard l(_m);
  return !_game.empty() ? "" : !_said.empty() ? _said : _waits;
}

void SimCard::waits(std::string words) {
  const std::lock_guard l(_m);
  _waits = std::move(words);
}

std::string SimCard::game() const {
  const std::lock_guard l(_m);
  return _game;
}

void SimCard::sticks(const RcChannels &c) {
  sim::Rc r{sim::Rc::kKind, c.heard, {}, static_cast<int16_t>(c.dbm), static_cast<uint16_t>(c.lq)};
  std::copy(c.ch.begin(), c.ch.end(), r.ch);
  const std::lock_guard l(_m);
  if (_to >= 0)
    send(_to, &r, sizeof r, MSG_NOSIGNAL | MSG_DONTWAIT); // (one that does not read: left out)
}

void SimCard::run() {
  raise_priority();
  const std::vector<uint64_t> noise = noise_words();
  std::minstd_rand dice;
  Client client;
  uint64_t gen = 1, seq = 0;
  uint64_t of_gen = 0, of_seq = 0; // the simulator's, of its last bank
  bool from_client = false;        // the last bank came from it
  double heard = -1e9;             // (steady_s) ... when
  double due = steady_s();         // the next bank of noise
  double looked = 0;

  const auto bank = [&](const uint8_t *data, double t_utc, double centre, const auto &whole) { // to the decoder; whole(): as Adapter::bank
    wsdr::BankMeta m;
    m.fs = PciFeed::kFs, m.centre_hz = centre, m.paths = 2, m.seq = seq, m.gen = static_cast<uint32_t>(gen), m.t_utc = t_utc;
    const std::lock_guard l(_sink->m);
    const bool ok = _sink->to ? _sink->to->bank(data, PciFeed::kBytes, m, whole) : whole();
    if (ok)
      seq++, _feed->put.fetch_add(1, std::memory_order_relaxed);
    return ok;
  };
  const auto set = [&](const std::string &game, const std::string &said, int to = -1) {
    const std::lock_guard l(_m);
    _game = game, _said = said, _to = to;
  };
  std::string turned_away; // the last one that was, as the log has it
  const auto take_in = [&] { // someone who connects: of this user, with a Hello within a moment
    const int s = accept4(_listen, nullptr, nullptr, SOCK_CLOEXEC);
    if (s < 0)
      return;
    ucred who{};
    socklen_t len = sizeof who;
    sim::Hello h{};
    pollfd p{s, POLLIN, 0};
    if (getsockopt(s, SOL_SOCKET, SO_PEERCRED, &who, &len) != 0 || who.uid != geteuid() || poll(&p, 1, 20) <= 0 || recv(s, &h, sizeof h, MSG_DONTWAIT) != sizeof h || std::memcmp(h.magic, sim::kMagic, 4) != 0) {
      ::close(s);
      return;
    }
    h.name[sizeof h.name - 1] = 0;
    const std::string name = h.name[0] ? h.name : "Simulator";
    const auto no = [&](sim::Welcome::Answer a, const char *why) {
      answer(s, a, -1);
      ::close(s);
      if (!client.there())
        set("", name + ": " + why);
      if (const std::string line = name + " not taken: " + why; line != turned_away) // (it asks twice a second)
        std::fprintf(stderr, "simulator: %s\n", line.c_str()), turned_away = line;
    };
    if (h.version != sim::kVersion)
      return no(sim::Welcome::Version, "it is made for another version of fpvNOW");
    const bool plain = h.video == sim::Video::Picture;
    if (h.video != sim::Video::Analog && !plain)
      return no(sim::Welcome::NotThisVideo, "it sends digital video, which is not taken yet");
    if (client.there())
      return no(sim::Welcome::Busy, "there is one already");
    const size_t size = plain ? sizeof(sim::PictureFeed) : sizeof(PciFeed);
    const int fd = memfd_create("fpvnow-sim", MFD_CLOEXEC | MFD_ALLOW_SEALING); // (sealed: it cannot be cut short under us)
    void *m = fd >= 0 && ftruncate(fd, static_cast<off_t>(size)) == 0 && fcntl(fd, F_ADD_SEALS, F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_SEAL) == 0 ? mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0) : MAP_FAILED;
    if (m != MAP_FAILED) {
      client.sock = s, client.at = 0;
      if (plain)
        client.pictures = static_cast<sim::PictureFeed *>(m);
      else
        client.feed = static_cast<PciFeed *>(m), client.feed->want_hz = _feed->want_hz.load();
      if (answer(s, sim::Welcome::Yes, fd)) {
        _wide = false, set(name, "", s);
        std::fprintf(stderr, "simulator: %s is there\n", name.c_str()), turned_away.clear();
      } else {
        client.close();
      }
    } else {
      ::close(s);
    }
    if (fd >= 0)
      ::close(fd);
  };

  while (!_stop) {
    const double now = steady_s();
    if (now - looked > 0.02) { // the one there is gone; someone new
      looked = now;
      pollfd p{client.sock, POLLIN, 0};
      sim::Shape b{};
      const bool says = client.there() && poll(&p, 1, 0) > 0;
      const ssize_t n = says && !(p.revents & (POLLHUP | POLLERR)) ? recv(client.sock, &b, sizeof b, MSG_DONTWAIT | MSG_TRUNC) : 0;
      if (n == sizeof b && b.kind == sim::Shape::kKind)
        _wide = b.wide;
      if (says && n == 0) {
        set("", ""); // (its socket is used no more)
        client.close();
        std::fprintf(stderr, "simulator: gone\n");
      }
      take_in(); // (only now: it may be the same one, back at once)
    }
    if (client.pictures) {
      sim::PictureFeed &f = *client.pictures;
      uint32_t put = f.put.load(std::memory_order_acquire);
      if (put == static_cast<uint32_t>(client.at)) {
        const timespec t{0, 5000000};
        syscall(SYS_futex, reinterpret_cast<uint32_t *>(&f.put), FUTEX_WAIT, put, &t, nullptr, 0);
        put = f.put.load(std::memory_order_acquire);
      }
      if (put != static_cast<uint32_t>(client.at)) { // (the newest only)
        client.at = put;
        const uint32_t n = (put - 1) % sim::PictureFeed::kSlots;
        if (const sim::PictureFeed::Meta m = f.meta[n]; m.width == sim::PictureFeed::kWidth && m.height > 0 && m.height <= sim::PictureFeed::kHeight && std::abs(m.t_utc - now_s()) < 1)
          plain(f.px[n], m.width, m.height, m.t_utc);
      }
      due = steady_s();
      continue;
    }
    if (client.feed) {
      PciFeed &f = *client.feed;
      const double want = _feed->want_hz;
      f.want_hz = want;
      uint64_t put = f.put.load(std::memory_order_acquire);
      if (put == client.at)
        feed_wait(f, put), put = f.put.load(std::memory_order_acquire);
      if (put - client.at > PciFeed::kBanks) // (behind by more than there is, or it counts wrong)
        client.at = put;
      while (client.at != put) {
        const uint64_t n = client.at++;
        const PciFeed::Meta m = f.meta[n % PciFeed::kBanks];
        if (!(std::abs(m.centre_hz - want) < 1e6) || !(std::abs(m.t_utc - now_s()) < 1)) // (of before a retune; or nonsense)
          continue;
        if (!from_client || m.gen != of_gen || m.seq <= of_seq || m.seq - of_seq > 1000)
          gen++, seq = 0;
        else
          seq += m.seq - of_seq - 1;
        from_client = true, of_gen = m.gen, of_seq = m.seq;
        if (bank(f.data[n % PciFeed::kBanks], m.t_utc, m.centre_hz, [&] {
              std::atomic_thread_fence(std::memory_order_acquire);
              return f.put.load(std::memory_order_relaxed) - n <= PciFeed::kBanks - 2;
            }))
          heard = steady_s();
        else
          seq++; // (written over meanwhile: a hole)
      }
    }
    const double t = steady_s();
    if (client.feed && t - heard < kStillS) {
      due = t;
      continue;
    }
    if (_quiet) {
      usleep(5000), due = t;
      continue;
    }
    if (from_client || t - due > 0.1) // (a new run)
      from_client = false, gen++, seq = 0, due = t;
    for (; due <= t; due += kBankS) {
      bank(reinterpret_cast<const uint8_t *>(noise.data() + dice() % (noise.size() - PciFeed::kBytes / 8)), now_s() - (t - due) - kBankS, _feed->want_hz, [] { return true; });
    }
    if (!client.feed)
      usleep(static_cast<useconds_t>(1e6 * kBankS));
  }
  set("", "");
}

} // namespace fpv
