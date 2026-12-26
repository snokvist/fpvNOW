// SPDX-License-Identifier: GPL-2.0-only
#include "crsf_serial.h"

#include <fcntl.h>
#include <glob.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>

namespace fpv {

namespace {
constexpr unsigned kBaud = 420000;                       // ExpressLRS receivers' (a board's own USB takes any)
constexpr double kTryS = 1, kGoneS = 3, kLinkedS = 1;    // a port tried for so long; a receiver silent for so long: looked for anew
}

std::vector<std::string> CrsfSerial::ports() {
  std::vector<std::string> v;
  glob_t g{};
  glob("/dev/ttyACM*", 0, nullptr, &g);
  glob("/dev/ttyUSB*", GLOB_APPEND, nullptr, &g);
  for (size_t i = 0; i < g.gl_pathc; i++)
    v.push_back(g.gl_pathv[i]);
  globfree(&g);
  return v;
}

bool CrsfSerial::open(const std::string &port) {
  _fd = ::open(port.c_str(), O_RDONLY | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
  _port = port.substr(port.rfind('/') + 1);
  if (_fd < 0 && errno == EACCES)
    _problem = "No permission to open " + _port;
  if (_fd < 0 || ioctl(_fd, TCGETS2, &_was) < 0) {
    if (_fd >= 0)
      ::close(_fd);
    return _fd = -1, false;
  }
  _was.c_cflag &= ~static_cast<tcflag_t>(HUPCL); // (its control lines stay when it is closed: they reset some boards)
  termios2 t = _was;
  t.c_iflag = t.c_oflag = t.c_lflag = 0;
  t.c_cflag = CS8 | CREAD | CLOCAL | BOTHER;
  t.c_ispeed = t.c_ospeed = kBaud;
  t.c_cc[VMIN] = 1, t.c_cc[VTIME] = 0; // (so that nothing there yet is not the same as unplugged)
  if (ioctl(_fd, TCSETS2, &t) < 0)
    return close(), false;
  ioctl(_fd, TCFLSH, TCIOFLUSH); // (what came before that went through the terminal's own handling)
  if (ioctl(_fd, TCGETS2, &t) == 0 && (t.c_ospeed < kBaud * 0.97 || t.c_ospeed > kBaud * 1.03)) // (what the adapter's chip made of it)
    return _problem = _port + " cannot do 420000 baud", close(), false;
  return true;
}

void CrsfSerial::close() {
  if (_fd >= 0)
    ioctl(_fd, TCSETS2, &_was), ::close(_fd);
  _fd = -1, forget();
}

void CrsfSerial::forget() { _b.clear(), _l = {}, _steady = {}, _heard_at = _linked_at = 0; }

const ElrsLink *CrsfSerial::read(double now) {
  if (_fd >= 0) {
    uint8_t d[4096];
    ssize_t n = 0;
    for (int k = 0; k < 16 && (n = ::read(_fd, d, sizeof d)) > 0; k++)
      take(d, static_cast<size_t>(n), now);
    if (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR)) { // (unplugged)
      close(), _since = now;
    } else if (now - std::max(_since, _heard_at) > (_heard_at > 0 ? kGoneS : kTryS)) {
      if (_heard_at > 0)
        forget(), _since = now + kGoneS; // (a radio switched off: its port first, and for longer)
      else if (_where().size() > 1)
        close();
      else
        _since = now;
    }
  }
  if (_fd < 0 && now - _since > kTryS) {
    _since = now;
    const std::vector<std::string> all = _where();
    if (all.empty() || _next % all.size() == 0) // (a new round)
      _problem.clear();
    if (!all.empty())
      open(all[_next++ % all.size()]);
  }
  _l.lost = now - _linked_at > kLinkedS;
  return _heard_at > 0 ? &_l : nullptr;
}

std::string CrsfSerial::words(double now) const {
  if (_heard_at <= 0)
    return !_problem.empty() ? _problem : "Looking for a receiver on USB. Is your radio on?";
  return _port + ": " + (now - _linked_at > kLinkedS ? "the receiver does not hear your radio" : "receiver " + std::to_string(_l.dbm) + " dBm, LQ " + std::to_string(_l.lq) + "%");
}

// Frames: 0xC8, length (of what follows), type, payload, CRC-8 of type and payload
void CrsfSerial::take(const uint8_t *d, size_t n, double now) {
  _b.insert(_b.end(), d, d + n);
  size_t i = 0;
  while (i + 2 <= _b.size()) {
    const size_t len = _b[i + 1];
    if (_b[i] != 0xC8 || len < 2 || len > 62) {
      i++;
      continue;
    }
    if (i + 2 + len > _b.size())
      break;
    if (crsf_crc(_b.data() + i + 2, len - 1) != _b[i + 1 + len]) {
      i++;
      continue;
    }
    frame(_b[i + 2], _b.data() + i + 3, len - 2, now);
    i += len + 2;
  }
  _b.erase(_b.begin(), _b.begin() + static_cast<long>(i));
}

void CrsfSerial::frame(uint8_t type, const uint8_t *d, size_t n, double now) {
  if (type == 0x14 && n >= 10) { // link statistics: -dBm of both antennas, LQ, SNR, ..
    _heard_at = now;
    _l.heard = d[2] > 0;
    _l.dbm = -(d[1] && d[1] < d[0] ? d[1] : d[0]), _l.lq = d[2], _l.snr = static_cast<int8_t>(d[3]);
    _linked_at = d[2] > 0 ? now : 0; // (0: what comes from now on is its failsafe's)
  } else if (type == 0x16 && n == 22) { // 16 channels of 11 bits
    _heard_at = now;
    if (now - _linked_at > kLinkedS) // (its failsafe's, or of what else the board has: no pilot's)
      return;
    int ch[5];
    for (size_t c = 0; c < 5; c++) {
      const size_t bit = 11 * c;
      ch[c] = (d[bit / 8] | d[bit / 8 + 1] << 8 | d[bit / 8 + 2] << 16) >> (bit % 8) & 2047;
    }
    for (size_t c = 0; c < 4; c++)
      _l.sticks[c] = std::clamp((ch[c] - 172) * 1023 / (1811 - 172), 0, 1023);
    _l.arm = ch[4] > 992;
    _l.sticks_at = now;
    _steady.add(_l);
  }
}

} // namespace fpv
