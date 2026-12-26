// SPDX-License-Identifier: GPL-2.0-only
#include "crsf_serial.h"

#include <asm/termbits.h> // (termios2: any speed)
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
  _port = port.substr(5); // (without /dev/)
  _problem = _fd < 0 && errno == EACCES ? "No permission to open " + _port : "";
  termios2 t{};
  if (_fd < 0 || ioctl(_fd, TCGETS2, &t) < 0)
    return close(), false;
  t.c_iflag = t.c_oflag = t.c_lflag = 0;
  t.c_cflag = CS8 | CREAD | CLOCAL | BOTHER; // (no HUPCL: its control lines stay when it is closed, which resets some boards)
  t.c_ispeed = t.c_ospeed = kBaud;
  if (ioctl(_fd, TCSETS2, &t) < 0)
    return close(), false;
  ioctl(_fd, TCFLSH, TCIFLUSH); // (what came before that went through the terminal's own handling)
  return true;
}

void CrsfSerial::close() {
  if (_fd >= 0)
    ::close(_fd);
  _fd = -1, _b.clear(), _l = {}, _steady = {}, _heard_at = _linked_at = 0;
}

const ElrsLink *CrsfSerial::read(double now) {
  if (_fd >= 0) {
    uint8_t d[4096];
    ssize_t n;
    while ((n = ::read(_fd, d, sizeof d)) > 0)
      take(d, static_cast<size_t>(n), now);
    if (now - std::max(_since, _heard_at) > (_heard_at > 0 ? kGoneS : kTryS))
      close(); // (unplugged, too: it is silent then)
  }
  if (_fd < 0 && now - _since > kTryS) {
    _since = now;
    if (const std::vector<std::string> all = ports(); !all.empty())
      open(all[_next++ % all.size()]);
  }
  _l.lost = now - _linked_at > kLinkedS;
  return _heard_at > 0 ? &_l : nullptr;
}

std::string CrsfSerial::words(double now) const {
  if (_heard_at <= 0)
    return !_problem.empty() ? _problem : "Looking for a receiver on USB (CRSF)";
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
    if (d[2] > 0)
      _linked_at = now;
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
