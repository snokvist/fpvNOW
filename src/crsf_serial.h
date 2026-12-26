// SPDX-License-Identifier: GPL-2.0-only
// An ExpressLRS receiver on a serial port (a USB adapter's, or a board that passes its UART on): the sticks as CRSF frames,
// beside or instead of what an adapter hears over the air. Only read, never written to.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "elrs_links.h"

namespace fpv {

class CrsfSerial {
public:
  ~CrsfSerial() { close(); }
  // Often (up to 40 times a second), while one is wanted: takes in what has come; with no receiver yet it goes through the ports, a
  // second each. The receiver's link; null: none found
  const ElrsLink *read(double now);
  void close();
  std::string words(double now) const; // how it stands
  static std::vector<std::string> ports(); // the serial ports on USB
  // (the tests, too) bytes as they came in, and what they made
  void take(const uint8_t *d, size_t n, double now);
  const ElrsLink &link() const { return _l; }

private:
  bool open(const std::string &port);
  void frame(uint8_t type, const uint8_t *d, size_t n, double now);
  int _fd = -1;
  std::string _port, _problem; // open, or why not
  size_t _next = 0;        // of the ports the one to try after this
  double _since = 0;       // this one opened
  double _heard_at = 0;    // its last good frame
  double _linked_at = 0;   // the receiver last said that it hears its transmitter
  std::vector<uint8_t> _b; // not yet whole frames
  Steady _steady;
  ElrsLink _l;
};

} // namespace fpv
