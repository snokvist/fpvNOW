// SPDX-License-Identifier: GPL-2.0-only
#include "sim_card.h"

#include <fcntl.h>
#include <poll.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <random>
#include <stdexcept>
#include <utility>
#include <vector>

#include "../sim/protocol.h"
#include "decode.h"
#include "gpu_frame.h"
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

// What a simulator's plain pictures come in: closed once none of them is shown any more
struct PlainBuffers {
  sim::Buffers what{};
  std::array<int, sim::Buffers::kSlots> fds;
  PlainBuffers() { fds.fill(-1); }
  PlainBuffers(const PlainBuffers &) = delete;
  PlainBuffers &operator=(const PlainBuffers &) = delete;
  ~PlainBuffers() {
    for (const int fd : fds)
      if (fd >= 0)
        ::close(fd);
  }
};

// The one that is connected, and the memory it writes
struct Client {
  int sock = -1;
  PciFeed *feed = nullptr;
  bool plain = false; // its pictures come as they are, in `buffers`, and `finished` is the newest (kind 0: none since the last look)
  sim::Finished finished{};
  sim::Sound sound{}; // what hear() had last, if that (kind 0: not)
  std::shared_ptr<PlainBuffers> buffers;
  uint64_t at = 0;
  Client() = default;
  Client(const Client &) = delete;
  Client &operator=(const Client &) = delete;
  ~Client() { close(); }
  bool there() const { return sock >= 0; }
  void close() {
    if (feed)
      munmap(feed, sizeof *feed), feed = nullptr;
    buffers.reset(), plain = false, finished = {};
    if (sock >= 0)
      ::close(sock), sock = -1;
  }
};

// The next thing it says; its length, 0: it is gone, < 0: nothing. What is of its pictures is taken in here
ssize_t hear(Client &c, sim::Shape &shape) {
  union {
    sim::Shape shape;
    sim::Buffers buffers;
    sim::Finished finished;
    sim::Sound sound;
  } u;
  u.shape = {}; // (the kind; the rest only as far as it came)
  c.sound.kind = 0;
  iovec v{&u, sizeof u};
  constexpr size_t kFds = sizeof PlainBuffers::fds;
  alignas(cmsghdr) char control[CMSG_SPACE(kFds)];
  msghdr m{};
  m.msg_iov = &v, m.msg_iovlen = 1, m.msg_control = control, m.msg_controllen = sizeof control;
  const ssize_t n = recvmsg(c.sock, &m, MSG_DONTWAIT | MSG_CMSG_CLOEXEC);
  auto got = std::make_shared<PlainBuffers>(); // (whatever came with it is closed with this)
  size_t fds = 0;
  for (const cmsghdr *x = n > 0 ? CMSG_FIRSTHDR(&m) : nullptr; x; x = CMSG_NXTHDR(&m, const_cast<cmsghdr *>(x)))
    if (x->cmsg_level == SOL_SOCKET && x->cmsg_type == SCM_RIGHTS)
      fds = x->cmsg_len - CMSG_LEN(0), std::memcpy(got->fds.data(), CMSG_DATA(x), std::min(fds, kFds));
  if (n == sizeof shape && u.shape.kind == sim::Shape::kKind)
    shape = u.shape;
  if (n == sizeof(sim::Finished) && u.finished.kind == sim::Finished::kKind)
    c.finished = u.finished;
  if (n == sizeof(sim::Buffers) && u.buffers.kind == sim::Buffers::kKind && c.plain) {
    const sim::Buffers &b = got->what = u.buffers;
    if (fds == kFds && b.width == 720 && (b.height == 576 || b.height == 480) && (b.format == kXbgr || b.format == kXrgb) && b.stride >= 720 * 4 && b.stride < 1 << 16)
      c.buffers = std::move(got);
    else
      std::fprintf(stderr, "simulator: pictures of %dx%d, %.4s: not taken\n", b.width, b.height, reinterpret_cast<const char *>(&b.format));
  }
  if (n > static_cast<ssize_t>(sim::Sound::size(0)) && u.sound.kind == sim::Sound::kKind && u.sound.n && u.sound.n <= sim::Sound::kMost && u.sound.rate == 100u * u.sound.n && n == static_cast<ssize_t>(sim::Sound::size(u.sound.n)))
    std::memcpy(&c.sound, &u.sound, static_cast<size_t>(n));
  return n;
}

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
    const std::lock_guard l(_sink->m); // (first: once there is an Adapter, plain pictures wake it)
    _pic = &pic;
  }
  return std::make_unique<Adapter>(slot, *_feed, _sink, gain_db, opts, pic);
}

double SimCard::plain() const { return steady_s() - _plain_at < 0.5 ? 1 / _plain_s : 0; }

// A picture of the game's as it is: past the decoder, to whoever waits for its fields
void SimCard::plain(std::shared_ptr<GpuFrame> f, double t) {
  const double now = steady_s(), since = now - _plain_at.exchange(now);
  _plain_s = since < 0.5 ? _plain_s + 0.05 * (since - _plain_s) : 0.02;
  _plain_lines = f->height;
  const std::lock_guard l(_sink->m);
  if (!_sink->to) // (Sim is closing)
    return;
  _pic->plain(f, t);
  _newest.swap(f), _newest_t = t;
  const uint64_t one = 1;
  [[maybe_unused]] const auto r = write(_pic->fd(), &one, sizeof one);
}

void SimCard::game_sound(const int16_t *s, size_t n, int rate, double t) {
  const std::lock_guard l(_sink->m);
  if (_sink->to)
    _pic->game_sound(s, n, rate, t);
}

bool SimCard::take(Field &into) {
  const std::lock_guard l(_sink->m);
  if (!_newest)
    return false;
  into.gpu = std::move(_newest), into.layered = false;
  into.width = into.gpu->width, into.height = into.gpu->height, into.y0 = 0, into.y1 = into.height;
  into.t_first = into.t_last = into.t_decoded = _newest_t, into.seq = ++_plain_seq, into.field = 0;
  return true;
}

std::string SimCard::words() const {
  const std::lock_guard l(_m);
  return !_game.empty() ? _mute ? "The game gives no picture: fpvnow.log says more" : "" : !_said.empty() ? _said : _waits;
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
  _line.put(c, steady_s());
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
  double came = 0;                 // the simulator that is there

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
    const auto welcome = [&](int fd) {
      if (answer(s, sim::Welcome::Yes, fd)) {
        _wide = false, set(name, "", s), came = steady_s();
        std::fprintf(stderr, "simulator: %s is there\n", name.c_str()), turned_away.clear();
      } else {
        client.close();
      }
    };
    if (plain) {
      client.sock = s, client.plain = true;
      return welcome(-1);
    }
    constexpr size_t size = sizeof(PciFeed);
    const int fd = memfd_create("fpvnow-sim", MFD_CLOEXEC | MFD_ALLOW_SEALING); // (sealed: it cannot be cut short under us)
    void *m = fd >= 0 && ftruncate(fd, static_cast<off_t>(size)) == 0 && fcntl(fd, F_ADD_SEALS, F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_SEAL) == 0 ? mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0) : MAP_FAILED;
    if (m != MAP_FAILED) {
      client.sock = s, client.at = 0, client.feed = static_cast<PciFeed *>(m), client.feed->want_hz = _feed->want_hz.load();
      welcome(fd);
    } else {
      ::close(s);
    }
    if (fd >= 0)
      ::close(fd);
  };

  const auto listen_to = [&](int ms) { // the one that is there: what it has said, or says within ms; or it is gone
    pollfd p{client.sock, POLLIN, 0};
    for (int k = 0; k < 16 && client.there() && poll(&p, 1, k ? 0 : ms) > 0; k++) {
      sim::Shape b{};
      const ssize_t n = p.revents & (POLLHUP | POLLERR) ? 0 : hear(client, b);
      if (const sim::Sound &h = client.sound; n > 0 && h.kind && std::abs(h.t_utc - now_s()) < 1)
        game_sound(h.s, h.n, static_cast<int>(h.rate), h.t_utc);
      if (b.kind == sim::Shape::kKind)
        _wide = b.wide;
      if (n == 0) {
        set("", ""); // (its socket is used no more)
        client.close();
        std::fprintf(stderr, "simulator: gone\n");
      }
    }
  };

  while (!_stop) {
    const double now = steady_s();
    if (now - looked > 0.02) { // the one there is gone; someone new
      looked = now;
      listen_to(0);
      take_in(); // (only now: it may be the same one, back at once)
    }
    if (client.plain) {
      listen_to(5);
      const sim::Finished m = std::exchange(client.finished, {}); // (the newest only)
      if (client.buffers && m.kind && m.set == client.buffers->what.set && m.slot < sim::Buffers::kSlots && std::abs(m.t_utc - now_s()) < 1) {
        const sim::Buffers &b = client.buffers->what;
        auto g = std::make_shared<GpuFrame>();
        g->fd = client.buffers->fds[m.slot], g->width = b.width, g->height = b.height, g->stride = b.stride, g->offset = b.offset, g->modifier = b.modifier, g->format = b.format;
        g->square = false, g->reused = true, g->hold = client.buffers;
        plain(std::move(g), m.t_utc);
      }
      due = steady_s();
      _mute = client.plain && due - std::max(came, _plain_at.load()) > 3;
      continue;
    }
    _mute = false;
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
