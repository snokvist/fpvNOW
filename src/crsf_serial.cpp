// SPDX-License-Identifier: GPL-2.0-only
#include "crsf_serial.h"

#include <fcntl.h>
#include <glob.h>
#include <linux/serial.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <fstream>
#include <utility>

namespace fpv {

namespace {
constexpr unsigned kBaud = 420000;                       // ExpressLRS receivers' (a board's own USB takes any)
constexpr double kTryS = 1, kLinkedS = 1; // a port tried for so long; the receiver's word that it hears its transmitter
constexpr double kStoodS = 0.5, kDrainS = 0.3; // nobody read for so long: what waits is old, here and in the board, and gone after
}

std::vector<std::string> CrsfSerial::ports(const std::string &dev, const std::string &sys) {
  std::vector<std::string> v;
  glob_t g{};
  glob((dev + "ttyACM*").c_str(), 0, nullptr, &g);
  glob((dev + "ttyUSB*").c_str(), GLOB_APPEND, nullptr, &g);
  for (size_t i = 0; i < g.gl_pathc; i++) {
    const std::string port = g.gl_pathv[i];
    std::string vendor; // (of the USB device; its interface is what "device" points to)
    std::ifstream(sys + port.substr(port.rfind('/') + 1) + "/device/../idVendor") >> vendor;
    if (vendor != "28de") // (Valve)
      v.push_back(port);
  }
  globfree(&g);
  return v;
}

bool CrsfSerial::open(const std::string &port) {
  _fd = ::open(port.c_str(), O_RDONLY | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
  _port = port.substr(port.rfind('/') + 1);
  std::string why = _fd < 0 && errno == EACCES ? "No permission to open " + _port : "";
  if (_fd >= 0 && ioctl(_fd, TCGETS2, &_was) < 0)
    ::close(_fd), _fd = -1;
  if (_fd >= 0) {
    _was.c_cflag &= ~static_cast<tcflag_t>(HUPCL); // (its control lines stay when it is closed: they reset some boards)
    if (!set())
      why = _port + " cannot do 420000 baud", close();
    else if (serial_struct s{}; ioctl(_fd, TIOCGSERIAL, &s) == 0) // (an FTDI chip holds back what comes for up to 16 ms, else; others do not know it)
      s.flags |= ASYNC_LOW_LATENCY, ioctl(_fd, TIOCSSERIAL, &s);
  }
  if (_problem.empty())
    _problem = why;
  return _fd >= 0;
}

bool CrsfSerial::set() {
  const auto right = [](const termios2 &t) { // (the speed: what the adapter's chip made of it)
    return !t.c_iflag && !t.c_lflag && t.c_cc[VMIN] == 1 && (t.c_cflag & (CSIZE | PARENB | CSTOPB | CRTSCTS)) == CS8 && t.c_ospeed > kBaud * 0.97 && t.c_ospeed < kBaud * 1.03;
  };
  termios2 t{};
  if (ioctl(_fd, TCGETS2, &t) == 0 && right(t))
    return true;
  t = _was;
  t.c_iflag = t.c_oflag = t.c_lflag = 0;
  t.c_cflag = CS8 | CREAD | CLOCAL | BOTHER;
  t.c_ispeed = t.c_ospeed = kBaud;
  t.c_cc[VMIN] = 1, t.c_cc[VTIME] = 0; // (so that nothing there yet is not the same as unplugged)
  return ioctl(_fd, TCSETS2, &t) == 0 && ioctl(_fd, TCGETS2, &t) == 0 && right(t);
}

void CrsfSerial::close() {
  if (_fd >= 0)
    ioctl(_fd, TCSETS2, &_was), ::close(_fd);
  _fd = -1, _found = false, forget();
}

void CrsfSerial::forget() { _b.clear(), _l = {}, _steady = {}, _linked_at = 0; }

const ElrsLink *CrsfSerial::read(double now) {
  if (now < _read_at || now - _read_at > kStoodS) // (its reader stood still, or the clock was set)
    forget(), _fresh_at = now + kDrainS, _since = std::min(_since, now);
  _read_at = now;
  if (_fd >= 0) {
    uint8_t d[4096];
    ssize_t n = 0;
    for (int k = 0; k < 16 && (n = ::read(_fd, d, sizeof d)) > 0; k++)
      if (now >= _fresh_at)
        take(d, static_cast<size_t>(n), now);
    if (n == 0 || (n < 0 && errno != EAGAIN && errno != EINTR)) { // (unplugged)
      if (_found)
        std::fprintf(stderr, "ELRS receiver: %s is gone\n", _port.c_str());
      close(), _since = now;
    } else if (now - std::max(_since, _linked_at) > kTryS) {
      _since = now;
      if (_found || _where().size() < 2)
        set(); // (another program may have changed it)
      else
        close(), _since = 0;
    }
  }
  if (_fd < 0 && now - _since > kTryS) {
    _since = now;
    const std::vector<std::string> all = _where();
    if (all.empty() || _next % all.size() == 0) // (a new round)
      _problem.clear();
    if (!all.empty() && open(all[_next++ % all.size()]))
      _fresh_at = now + kDrainS;
  }
  _l.lost = now - _linked_at > kLinkedS;
  return _found ? &_l : nullptr;
}

std::string CrsfSerial::words(double now) const {
  if (!_found)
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
    _l.heard = d[2] > 0;
    _l.dbm = -(d[1] && d[1] < d[0] ? d[1] : d[0]), _l.lq = d[2], _l.snr = static_cast<int8_t>(d[3]);
    _linked_at = d[2] > 0 ? now : 0; // (0: what comes from now on is its failsafe's)
    if (d[2] > 0 && !std::exchange(_found, true) && !_port.empty())
      std::fprintf(stderr, "ELRS receiver: found on %s\n", _port.c_str());
  } else if (type == 0x16 && n == 22) { // 16 channels of 11 bits
    if (now - _linked_at > kLinkedS) // (its failsafe's, or of what else the board has: no pilot's)
      return;
    RcChannels all{true, {}, _l.dbm, _l.lq};
    auto &ch = all.ch;
    for (size_t c = 0; c < 16; c++) {
      const size_t bit = 11 * c;
      ch[c] = static_cast<uint16_t>((d[bit / 8] | d[bit / 8 + 1] << 8 | d[bit / 8 + 2] << 16) >> (bit % 8) & 2047); // (the last one's third byte: the CRC, none of it kept)
    }
    for (size_t c = 0; c < 4; c++)
      _l.sticks[c] = std::clamp((ch[c] - 172) * 1023 / (1811 - 172), 0, 1023);
    // (channel 5 is off only right at its end: a switch's middle may arm. ExpressLRS 4 says on channel 14 when another switch armed it)
    _l.arm = ch[4] > 300 || ch[13] > 992;
    _l.sticks_at = now;
    _steady.add(_l);
    if (channels)
      channels(all);
  }
}

} // namespace fpv
