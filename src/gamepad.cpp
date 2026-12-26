// SPDX-License-Identifier: GPL-2.0-only
#include "gamepad.h"

#include <fcntl.h>
#include <glob.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>

namespace fpv {
namespace {

constexpr double kFirstS = 0.4, kNextS = 0.1; // held: again after, then every

bool has(const unsigned char *bits, int i) { return bits[i / 8] >> i % 8 & 1; }

// A gamepad by the kernel's names: A, and a D-pad. (An EdgeTX radio on USB has no D-pad: its switches would be the buttons)
bool is_pad(int fd) {
  unsigned char key[KEY_MAX / 8 + 1] = {0}, abs[ABS_MAX / 8 + 1] = {0};
  return ioctl(fd, EVIOCGBIT(EV_KEY, sizeof key), key) >= 0 && has(key, BTN_SOUTH) &&
         (has(key, BTN_DPAD_UP) || (ioctl(fd, EVIOCGBIT(EV_ABS, sizeof abs), abs) >= 0 && has(abs, ABS_HAT0Y)));
}

} // namespace

void PadKeys::event(const input_event &e, double now, std::vector<unsigned> &keys) {
  const auto press = [&](unsigned k) {
    keys.push_back(k);
    _held = k == KEY_UP || k == KEY_DOWN ? k : 0, _again = now + kFirstS;
  };
  if (e.type == EV_SYN && e.code == SYN_DROPPED) { // (some were lost: perhaps that it was let go)
    _held = 0;
  } else if (e.type == EV_ABS && (e.code == ABS_HAT0X || e.code == ABS_HAT0Y)) {
    if (e.value == 0)
      _held = 0;
    else
      press(e.code == ABS_HAT0Y ? (e.value < 0 ? KEY_UP : KEY_DOWN) : e.value < 0 ? KEY_LEFT : KEY_RIGHT);
  } else if (e.type == EV_KEY && e.value == 0) {
    _held = e.code == BTN_DPAD_UP || e.code == BTN_DPAD_DOWN ? 0 : _held;
  } else if (e.type == EV_KEY && e.value == 1) {
    switch (e.code) {
    case BTN_DPAD_UP: return press(KEY_UP);
    case BTN_DPAD_DOWN: return press(KEY_DOWN);
    case BTN_DPAD_LEFT:
    case BTN_EAST: return press(KEY_LEFT);
    case BTN_DPAD_RIGHT: return press(KEY_RIGHT);
    case BTN_SOUTH: return press(KEY_ENTER);
    case BTN_START: return press(KEY_M);
    default: break;
    }
  }
}

void PadKeys::held(double now, std::vector<unsigned> &keys) {
  if (_held && now >= _again)
    keys.push_back(_held), _again = now + kNextS;
}

Gamepad::Gamepad() : _news(inotify_init1(IN_NONBLOCK | IN_CLOEXEC)) {
  inotify_add_watch(_news, "/dev/input", IN_CREATE | IN_ATTRIB); // (IN_ATTRIB: only then may this user open it)
  look();
}

Gamepad::~Gamepad() {
  for (const Pad &p : _pads)
    close(p.fd);
  if (_news >= 0)
    close(_news);
}

void Gamepad::look() {
  glob_t g{};
  glob("/dev/input/event*", 0, nullptr, &g);
  for (size_t i = 0; i < g.gl_pathc; i++) {
    struct stat st{};
    if (stat(g.gl_pathv[i], &st) != 0 || std::any_of(_pads.begin(), _pads.end(), [&](const Pad &p) { return p.dev == st.st_rdev; }))
      continue;
    const int fd = open(g.gl_pathv[i], O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0)
      continue;
    input_id id{};
    if (is_pad(fd) && ioctl(fd, EVIOCGID, &id) >= 0)
      _pads.push_back({fd, st.st_rdev, id.vendor == 0x28de && id.product == 0x11ff, {}});
    else
      close(fd);
  }
  globfree(&g);
}

std::vector<unsigned> Gamepad::read(double now, bool active) {
  // the pads first: one that is gone may be back under its old name
  std::vector<unsigned> keys;
  // (where Steam makes one, the pad it is made from is there too: each press would count twice)
  const bool steam = std::any_of(_pads.begin(), _pads.end(), [](const Pad &p) { return p.steam; });
  for (auto p = _pads.begin(); p != _pads.end();) {
    const bool counts = active && p->steam == steam;
    std::vector<unsigned> other;
    input_event e;
    ssize_t n;
    while ((n = ::read(p->fd, &e, sizeof e)) == static_cast<ssize_t>(sizeof e))
      p->keys.event(e, now, counts ? keys : other);
    if (n < 0 && errno == ENODEV) { // (unplugged)
      close(p->fd), p = _pads.erase(p);
      continue;
    }
    if (counts)
      p->keys.held(now, keys);
    else
      p->keys.let_go();
    ++p;
  }
  char news[4096];
  bool changed = false;
  while (::read(_news, news, sizeof news) > 0)
    changed = true;
  if (changed)
    look();
  return keys;
}

} // namespace fpv
