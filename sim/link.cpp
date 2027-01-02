// SPDX-License-Identifier: GPL-2.0-only
#include "link.h"

#include <fcntl.h>
#include <pthread.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <utility>

namespace sim {
namespace {

using Clock = std::chrono::steady_clock;

double utc() {
  timespec t;
  clock_gettime(CLOCK_REALTIME, &t);
  return static_cast<double>(t.tv_sec) + 1e-9 * static_cast<double>(t.tv_nsec);
}

double steady() { return std::chrono::duration<double>(Clock::now().time_since_epoch()).count(); }

} // namespace

Link::Link(std::string name, Transmitter::Standard s, double hz, std::string socket, Air air, bool plain)
    : _name(std::move(name)), _socket(std::move(socket)), _standard(s), _plain(plain), _hz(hz), _air(std::move(air)), _thread([this] { run(); }) {}

Link::~Link() {
  _stop = true;
  _thread.join();
}

void Link::picture(const uint8_t *rgba, int width, int height) {
  picture(width, height, [&](uint8_t *to) { std::memcpy(to, rgba, static_cast<size_t>(width) * static_cast<size_t>(height) * 4); });
}

void Link::picture(int width, int height, const std::function<void(uint8_t *)> &put) {
  const std::lock_guard f(_filling);
  if (_plain)
    return;
  _fill.px.resize(static_cast<size_t>(width) * static_cast<size_t>(height) * 4);
  put(_fill.px.data());
  _fill.width = width, _fill.height = height;
  const std::lock_guard l(_m); // (only now: the transmitter does not wait for the copy)
  std::swap(_fill, _next), _new = true;
}

void Link::buffers(const Buffers &what, const std::array<int, Buffers::kSlots> &fds) {
  const std::lock_guard f(_filling);
  const uint32_t set = _buffers.set + 1;
  _buffers = what, _buffers.kind = Buffers::kKind, _buffers.set = set, _fds = fds;
}

void Link::finished(uint32_t slot) {
  const std::lock_guard f(_filling);
  const Finished p{Finished::kKind, static_cast<uint16_t>(slot), _buffers.set, utc()};
  if (_to >= 0 && _buffers.set)
    ::send(_to, &p, sizeof p, MSG_NOSIGNAL | MSG_DONTWAIT); // (one that does not read: left out)
}

void Link::sound(const float *left_right, size_t frames, uint32_t rate) {
  const size_t each = rate / 100;
  if (!frames || rate < 8000 || rate % 100 || each > Sound::kMost)
    return;
  const std::lock_guard f(_filling);
  if (rate != _sound.rate)
    _sound = {Sound::kKind, static_cast<uint16_t>(each), rate, 0, {}}, _sound_n = 0, _sound_t = 0;
  // It comes in lumps, as the game has time. So its times go on by its own count, and follow the clock gently
  const double now = utc(), step = 1. / rate, end = _sound_t + static_cast<double>(frames) * step;
  _sound_t = std::abs(now - end) > 0.1 ? now : end + 0.05 * (now - end);
  for (size_t i = 0; i < frames; i++) {
    const float s = 0.5f * (left_right[2 * i] + left_right[2 * i + 1]);
    _sound.s[_sound_n++] = static_cast<int16_t>(std::lround(32767 * std::clamp(std::isfinite(s) ? s : 0, -1.f, 1.f)));
    if (_sound_n < each)
      continue;
    _sound_n = 0, _sound.t_utc = _sound_t - static_cast<double>(frames - 1 - i) * step;
    if (_to >= 0)
      ::send(_to, &_sound, Sound::size(each), MSG_NOSIGNAL | MSG_DONTWAIT);
  }
}

bool Link::tell(int sock, const Buffers &b) { // (under _filling)
  iovec v{const_cast<Buffers *>(&b), sizeof b};
  alignas(cmsghdr) char c[CMSG_SPACE(sizeof _fds)]{};
  msghdr m{};
  m.msg_iov = &v, m.msg_iovlen = 1, m.msg_control = c, m.msg_controllen = sizeof c;
  cmsghdr *x = CMSG_FIRSTHDR(&m);
  x->cmsg_level = SOL_SOCKET, x->cmsg_type = SCM_RIGHTS, x->cmsg_len = CMSG_LEN(sizeof _fds);
  std::memcpy(CMSG_DATA(x), _fds.data(), sizeof _fds);
  return sendmsg(sock, &m, MSG_NOSIGNAL | MSG_DONTWAIT) == sizeof b;
}

uint64_t Link::wait_field(uint64_t was, Clock::time_point until) {
  std::unique_lock l(_m);
  _begun.wait_until(l, until, [&] { return _fields != was; });
  return _fields;
}

std::string Link::problem() const {
  const std::lock_guard l(_m);
  return _problem;
}

Sticks Link::sticks() const { return sticks(steady()); }

Sticks Link::sticks(double at) const {
  const std::lock_guard l(_m);
  auto h = _heard.rbegin();
  while (h != _heard.rend() && h->at > at)
    h++;
  if (h == _heard.rend())
    return {};
  Sticks s = h->s;
  if (at - h->at > 0.5)
    s.heard = s.armed = false;
  return s;
}

bool Link::listen(int sock) {
  for (;;) {
    Rc r;
    const ssize_t n = recv(sock, &r, sizeof r, MSG_DONTWAIT | MSG_TRUNC);
    if (n <= 0)
      return n < 0 && (errno == EAGAIN || errno == EINTR);
    if (n != sizeof r || r.kind != Rc::kKind)
      continue;
    const std::lock_guard l(_m);
    Sticks s = _heard.empty() ? Sticks{} : _heard.back().s;
    s.heard = r.heard, s.dbm = r.dbm, s.lq = r.lq;
    if (r.heard) {
      for (size_t c = 0; c < 16; c++)
        s.ch[c] = std::clamp((static_cast<float>(r.ch[c]) - 991.5f) / 819.5f, -1.f, 1.f);
      _packets++;
    }
    s.armed = r.heard && (r.ch[4] > 300 || r.ch[13] > 992); // (CrsfSerial's)
    _heard.push_back({steady(), s});
    while (_heard.size() > 1 && _heard[1].at < _heard.back().at - 0.25) // (the one before a gap stays: until this one it was the last heard)
      _heard.pop_front();
  }
}

bool Link::connect(int &sock, void *&feed, size_t size) {
  sock = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
  sockaddr_un a{};
  a.sun_family = AF_UNIX;
  const size_t n = std::min(_socket.size(), sizeof a.sun_path);
  std::memcpy(a.sun_path, _socket.data(), n);
  a.sun_path[0] = 0;
  const timeval tv{1, 0}; // (an fpvNOW that hangs)
  setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv), setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv); // (the latter: connect's, too)
  ucred who{};
  socklen_t len = sizeof who;
  std::string why;
  int fd = -1;
  bool welcome = false;
  if (sock >= 0 && ::connect(sock, reinterpret_cast<sockaddr *>(&a), static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + n)) == 0 && getsockopt(sock, SOL_SOCKET, SO_PEERCRED, &who, &len) == 0 && who.uid == geteuid()) { // (another user's is not ours)
    Hello h{};
    std::memcpy(h.magic, kMagic, 4);
    h.version = kVersion, h.video = _plain ? Video::Picture : Video::Analog;
    _name.copy(h.name, sizeof h.name - 1);
    Welcome w{};
    iovec v{&w, sizeof w};
    alignas(cmsghdr) char c[CMSG_SPACE(sizeof(int))];
    msghdr m{};
    m.msg_iov = &v, m.msg_iovlen = 1, m.msg_control = c, m.msg_controllen = sizeof c;
    if (::send(sock, &h, sizeof h, MSG_NOSIGNAL) == sizeof h && recvmsg(sock, &m, MSG_CMSG_CLOEXEC) == sizeof w && std::memcmp(w.magic, kMagic, 4) == 0) {
      if (const cmsghdr *x = CMSG_FIRSTHDR(&m); x && x->cmsg_level == SOL_SOCKET && x->cmsg_type == SCM_RIGHTS)
        std::memcpy(&fd, CMSG_DATA(x), sizeof fd);
      welcome = w.answer == Welcome::Yes;
      why = w.answer == Welcome::Version        ? "fpvNOW is of another version (" + std::to_string(w.version) + ", this is " + std::to_string(kVersion) + ")"
            : w.answer == Welcome::NotThisVideo ? "fpvNOW does not take this kind of video"
            : w.answer == Welcome::Busy         ? "fpvNOW has another simulator"
                                                : "";
    } else {
      why = "fpvNOW did not answer";
    }
  }
  struct stat st{};
  void *p = fd >= 0 && (fcntl(fd, F_GET_SEALS) & F_SEAL_SHRINK) && fstat(fd, &st) == 0 && st.st_size == static_cast<off_t>(size) ? mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0) : MAP_FAILED;
  if (fd >= 0)
    ::close(fd);
  {
    const std::lock_guard l(_m);
    _problem = why;
  }
  if (_plain && welcome) // (nothing is shared)
    return true;
  if (p != MAP_FAILED) {
    feed = p;
    return true;
  }
  if (sock >= 0)
    ::close(sock);
  return false;
}

void Link::run() {
  while (!_stop) {
    int sock = -1;
    void *feed = nullptr;
    constexpr size_t size = sizeof(fpv::PciFeed);
    if (!connect(sock, feed, size)) {
      for (int i = 0; i < 10 && !_stop; i++)
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
      continue;
    }
    _connected = true;
    {
      const std::lock_guard f(_filling);
      _to = sock;
    }
    if (_plain)
      beat(sock);
    else
      send(sock, *static_cast<fpv::PciFeed *>(feed));
    {
      const std::lock_guard f(_filling);
      _to = -1;
    }
    _connected = false;
    {
      const std::lock_guard l(_m);
      _heard.clear();
    }
    if (feed)
      munmap(feed, size);
    ::close(sock);
  }
}

void Link::beat(int sock) {
  const auto field = std::chrono::nanoseconds(_standard == Transmitter::Standard::Ntsc ? 16683333 : 20000000);
  Clock::time_point next = Clock::now();
  int shape = 0;
  uint32_t told = 0; // the set of buffers that fpvNOW knows
  while (!_stop) {
    {
      const std::lock_guard f(_filling);
      if (_buffers.set != told && tell(sock, _buffers))
        told = _buffers.set;
    }
    if (const auto now = Clock::now(); now >= next) {
      next = now > next + 5 * field ? now + field : next + field; // (it was stopped: from now on)
      const std::lock_guard l(_m);
      _fields++, _begun.notify_all();
    }
    if (!listen(sock))
      return;
    if (const Shape s{Shape::kKind, _wide}; s.wide != shape && ::send(sock, &s, sizeof s, MSG_NOSIGNAL | MSG_DONTWAIT) == sizeof s)
      shape = s.wide;
    std::this_thread::sleep_until(std::min(next, Clock::now() + std::chrono::milliseconds(1)));
  }
}

void Link::send(int sock, fpv::PciFeed &feed) {
  // (a late bank is a hole in the picture: before the game's own threads, where that is allowed)
  sched_param sp{};
  sp.sched_priority = 5;
  if (pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp) != 0)
    setpriority(PRIO_PROCESS, static_cast<id_t>(gettid()), -10);
  Transmitter tx(_standard, [this] { // (each field)
    const std::lock_guard l(_m);
    _fields++, _begun.notify_all();
    if (std::exchange(_new, false))
      std::swap(_next, _now);
    return _now.px.empty() ? Image{} : Image{_now.px.data(), _now.width, _now.height};
  });
  constexpr size_t kN = fpv::PciFeed::kBytes / 8;
  const auto length = [](uint64_t banks) { return std::chrono::nanoseconds(static_cast<int64_t>(static_cast<double>(banks) * kN / fpv::PciFeed::kFs * 1e9)); };
  uint64_t put = feed.put, seq = 0, gen = 0, since = 0; // since: banks since `start`
  double centre = 0, start_utc = 0;
  Clock::time_point start;
  int shape = 0; // (as fpvNOW has it)
  while (!_stop) {
    const double want = std::round(feed.want_hz / 5e6) * 5e6;
    const auto now = Clock::now();
    const bool behind = gen && now > start + length(since) + std::chrono::milliseconds(50); // (it was stopped, or has too little of the processor)
    const bool set = std::abs(utc() - start_utc - std::chrono::duration<double>(now - start).count()) > 0.1; // (the clock; or the computer slept)
    if (!gen || want != centre || behind || set) { // a new run of the stream
      _late += behind;
      centre = want, gen++, seq = since = 0, start = Clock::now(), start_utc = utc();
    }
    fpv::PciFeed::Meta &m = feed.meta[put % fpv::PciFeed::kBanks];
    m = {seq++, start_utc + static_cast<double>(since * kN) / fpv::PciFeed::kFs, centre, gen};
    tx.make(kN, _hz - centre, _air ? _air() : std::array{_cn[0].load(), _cn[1].load()}, feed.data[put % fpv::PciFeed::kBanks]);
    std::this_thread::sleep_until(start + length(++since)); // (a receiver has a bank once its last sample came)
    feed.put.store(++put, std::memory_order_release);
    fpv::feed_wake(feed);
    if (!listen(sock)) // (each 0.4 ms)
      return;
    if (const Shape s{Shape::kKind, _wide}; s.wide != shape && ::send(sock, &s, sizeof s, MSG_NOSIGNAL | MSG_DONTWAIT) == sizeof s)
      shape = s.wide;
  }
}

} // namespace sim
