// SPDX-License-Identifier: GPL-2.0-only
// An ExpressLRS receiver on a serial port (a USB adapter's, or a board that passes its UART on): the sticks as CRSF frames,
// beside or instead of what an adapter hears over the air. Only read, never written to.
#pragma once
#include <asm/termbits.h> // (termios2: any speed)

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "elrs_links.h"

namespace fpv {

struct RcChannels { // what a receiver on a serial port says, as it says it
  bool heard = false;           // its transmitter; without: the channels are the last ones, or none
  std::array<uint16_t, 16> ch{}; // 172 .. 1811, the middle 992
  int dbm = 0, lq = 0;
};

class CrsfSerial {
public:
  // The serial ports on USB, without the Steam Deck's own controller, which has one too (dev, sys: other folders for the tests)
  static std::vector<std::string> ports(const std::string &dev = "/dev/", const std::string &sys = "/sys/class/tty/");
  explicit CrsfSerial(std::function<std::vector<std::string>()> where = [] { return ports(); }) : _where(std::move(where)) {} // (another: the tests)
  ~CrsfSerial() { close(); }
  // Often (up to 40 times a second), while one is wanted: takes in what has come. With no receiver yet it goes through the ports, a
  // second each; the one that has one is kept until it is unplugged. The receiver's link; null: none found
  const ElrsLink *read(double now);
  void close();
  int fd() const { return _fd; } // to wait for more on (-1: no port is open)
  std::function<void(const RcChannels &)> channels; // gets each packet's as it is read
  std::string words(double now) const; // how it stands
  // (the tests, too) bytes as they came in, and what they made
  void take(const uint8_t *d, size_t n, double now);
  const ElrsLink &link() const { return _l; }

private:
  bool open(const std::string &port);
  bool set(); // the port's speed and the like, if they are not so; false: it cannot
  void frame(uint8_t type, const uint8_t *d, size_t n, double now);
  void forget();
  std::function<std::vector<std::string>()> _where;
  int _fd = -1;
  termios2 _was{};             // the port's settings before
  std::string _port, _problem; // open; why one is not (the first of this round)
  size_t _next = 0;            // of the ports the one to try after this
  bool _found = false;         // the port's receiver has heard its transmitter
  double _read_at = 0;         // read() last
  double _fresh_at = 0;        // what comes before that is old
  double _since = 0;           // this port opened, or looked after
  double _linked_at = 0;       // the receiver last said that it hears its transmitter
  std::vector<uint8_t> _b;     // not yet whole frames
  Steady _steady;
  ElrsLink _l;
};

} // namespace fpv
