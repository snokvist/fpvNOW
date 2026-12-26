// SPDX-License-Identifier: GPL-2.0-only
#include "gamepad.h"

#include <fcntl.h>
#include <sys/inotify.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <filesystem>
#include <fstream>

namespace fpv {
namespace {

constexpr double kFirstS = 0.4, kNextS = 0.1; // held: again after, then every

// What the kernel says of a device, without opening it (that can take tens of milliseconds, and wakes some)
std::string says(const std::string &dir, const char *what) {
  std::string s;
  std::getline(std::ifstream(dir + what), s);
  return s;
}

bool has(std::string words, int bit) { // (hexadecimal words of 64 bits, the highest first)
  for (; bit >= 64; bit -= 64) {
    if (words.find(' ') == words.npos)
      return false;
    words.erase(words.rfind(' '));
  }
  words.erase(0, words.rfind(' ') + 1);
  return std::strtoull(words.c_str(), nullptr, 16) >> bit & 1;
}

} // namespace

void PadKeys::event(const input_event &e, double now, std::vector<unsigned> &keys) {
  if (e.type == EV_SYN && e.code == SYN_DROPPED) { // (some were lost: perhaps that it was let go)
    *this = {};
  } else if (e.type == EV_SYN && e.code == SYN_REPORT) {
    dpad(now, keys);
  } else if (e.type == EV_ABS && (e.code == ABS_HAT0X || e.code == ABS_HAT0Y)) {
    (e.code == ABS_HAT0X ? _x : _y) = e.value;
  } else if (e.type == EV_KEY && e.code >= BTN_DPAD_UP && e.code <= BTN_DPAD_RIGHT) {
    const bool first = e.code == BTN_DPAD_UP || e.code == BTN_DPAD_LEFT;
    (e.code == BTN_DPAD_LEFT || e.code == BTN_DPAD_RIGHT ? _x : _y) = !e.value ? 0 : first ? -1 : 1;
  } else if (e.type == EV_KEY && e.value == 1) {
    if (const unsigned k = e.code == BTN_SOUTH ? KEY_ENTER : e.code == BTN_EAST ? KEY_LEFT : e.code == BTN_START ? KEY_M : 0)
      keys.push_back(k), _step = _held = 0;
  }
}

// One step each time it is pressed. A corner is none: right and left select and go back, and a thumb is easily a little beside up or down
void PadKeys::dpad(double now, std::vector<unsigned> &keys) {
  const unsigned k = _x && _y ? 0 : _y ? (_y < 0 ? KEY_UP : KEY_DOWN) : _x ? (_x < 0 ? KEY_LEFT : KEY_RIGHT) : 0;
  if (!_x && !_y) {
    _out = false, _step = 0;
  } else if (!_out) {
    _out = true, _step = k, _again = now + kFirstS;
    if (k)
      keys.push_back(k);
  }
  _held = k == _step && _y ? k : 0; // (rolled to a corner and back: on it goes)
}

void PadKeys::held(double now, std::vector<unsigned> &keys) {
  if (_held && now >= _again)
    keys.push_back(_held), _again = now + kNextS;
}

Gamepad::Gamepad(std::string dev, std::string sys) : _dev(std::move(dev)), _sys(std::move(sys)), _news(inotify_init1(IN_NONBLOCK | IN_CLOEXEC)) {
  inotify_add_watch(_news, _dev.c_str(), IN_CREATE | IN_ATTRIB); // (IN_ATTRIB: only then may this user open it)
  look();
}

Gamepad::~Gamepad() {
  for (const Pad &p : _pads)
    close(p.fd);
  if (_news >= 0)
    close(_news);
}

void Gamepad::look() {
  std::error_code none;
  for (const auto &f : std::filesystem::directory_iterator(_dev, none)) {
    const std::string name = f.path().filename(), dir = _sys + name + "/device/";
    if (!name.starts_with("event") || std::any_of(_pads.begin(), _pads.end(), [&](const Pad &p) { return p.name == name; }))
      continue;
    // a gamepad by the kernel's names: A, and a D-pad. (An EdgeTX radio on USB has no D-pad: its switches would be the buttons)
    const std::string keys = says(dir, "capabilities/key");
    if (!has(keys, BTN_SOUTH) || !(has(keys, BTN_DPAD_UP) || has(says(dir, "capabilities/abs"), ABS_HAT0Y)))
      continue;
    if (const int fd = open(f.path().c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC); fd >= 0)
      _pads.push_back({name, fd, says(dir, "id/vendor") == "28de" && says(dir, "id/product") == "11ff", {}});
  }
}

std::vector<unsigned> Gamepad::read(double now, bool active) {
  std::vector<unsigned> keys;
  bool changed = false;
  const bool mine = active && _was; // (what waits when the window has just got the keyboard was pressed before)
  _was = active;
  // (where Steam makes one, the pad it is made from is there too: each press would count twice)
  const bool steam = std::any_of(_pads.begin(), _pads.end(), [](const Pad &p) { return p.steam; });
  for (auto p = _pads.begin(); p != _pads.end();) {
    const bool counts = mine && p->steam == steam;
    input_event e;
    ssize_t n;
    while ((n = ::read(p->fd, &e, sizeof e)) == static_cast<ssize_t>(sizeof e))
      if (counts)
        p->keys.event(e, now, keys);
    if (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR)) { // (unplugged; another may have its name already)
      close(p->fd), p = _pads.erase(p), changed = true;
      continue;
    }
    if (counts)
      p->keys.held(now, keys);
    else
      p->keys = {};
    ++p;
  }
  char news[4096];
  while (::read(_news, news, sizeof news) > 0)
    changed = true;
  if (changed)
    look();
  return keys;
}

} // namespace fpv
