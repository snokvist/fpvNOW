// SPDX-License-Identifier: GPL-2.0-only
// The digital link: waybeam-now's now_link (the one beside this program), run as a child on the first 8812BU. It receives
// the camera's video and sends it on to a socket (h265.h), and says how the link is twenty times a second. With
// retransmission it also TRANSMITS: the acknowledgements and receipts the camera resends by, and none of it needs the
// camera's key. Started again when it ends or its settings change; ended with this program, however that ends.
#pragma once
#include <sys/types.h>

#include <atomic>
#include <future>
#include <optional>
#include <string>
#include <vector>

#include "usb_adapters.h"

namespace fpv {

// The camera's key, kept in a file only its owner can read. typed: the camera's passphrase (8 to 63 printable ASCII
// characters, made into the key as waybeam-now's docs/DISTRIBUTION.md says) or the key itself (32 hex digits)
std::string link_key(const std::string &typed); // "": neither
bool save_link_key(const std::string &typed);
void forget_link_key();
bool has_link_key();

class LinkProcess {
public:
  struct Config {
    int camera = 0, channel = 0; // its link id and Wi-Fi channel
    bool retransmit = true;      // false: nothing is sent at all (now_link --mute)
    int tx_qdb = 0;              // the transmit power, in quarter dB under the chip's own (0: that)
    int key_changes = 0;         // (counted up for a new key: started again with it)
    bool operator==(const Config &) const = default;
  };
  // What now_link last said, less than half a second ago (else all unknown)
  struct Live {
    bool known = false;
    bool up = false;                                   // both ways: the camera hears this ground
    std::string key;                                   // whose the camera holds: "ours", "other", "none", "" unknown
    bool other_ground = false;                         // the camera is linked to another one
    std::optional<double> received, lost, repaired, rssi; // video packets a second; % of frames; % of packets; dBm
  };

  LinkProcess(Config c, std::string video_out, const std::atomic<bool> &stop); // stop: the program is ending
  ~LinkProcess();
  LinkProcess(const LinkProcess &) = delete;
  LinkProcess &operator=(const LinkProcess &) = delete;
  void set(const Config &c) { // (at once, not after a failed start's wait)
    if (c != _want)
      _want = c, _next = 0;
  }
  void tick(); // often, on the thread that made it (the child ends with that thread)
  Live live() const;
  double up_since() const { return _pid > 0 ? _started : 0; } // (system clock; 0: not running)
  const std::string &problem() const { return _problem; }     // why it does not run; "" nothing wrong

private:
  void read_live();
  void start(const std::vector<Plugged> &there);
  void ended(int status);

  const std::atomic<bool> &_stop;
  Config _want, _runs;
  std::string _video, _live_name, _dir;
  int _live_fd = -1;
  std::future<std::vector<Plugged>> _finding; // the adapters, on a thread of its own: a switch to USB 3 takes a moment
  bool _usb2 = false;                         // one stayed at USB 2 after a switch: used as it is, until it is unplugged
  pid_t _pid = -1;
  bool _asked = false, _first = true; // asked to end; not started before
  double _started = 0, _asked_at = 0, _next = 0, _wait = 1;
  std::string _problem;
  Live _live;
  double _live_at = 0;
};

} // namespace fpv
