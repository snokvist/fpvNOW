// SPDX-License-Identifier: GPL-2.0-only
// The digital link: waybeam-now's now_link (the one beside this program), run as a child on one USB adapter (the one chosen,
// else the first), a second one helping it receive; or on the computer's own card where that can (card.h), chosen or with no other. It receives
// the camera's video and sends it on to a socket (h265.h), and says how the link is twenty times a second. With
// retransmission it also TRANSMITS: the acknowledgements and receipts the camera resends by, and none of it needs the
// camera's key. Started again when it ends or its settings change; ended with this program, however that ends.
#pragma once
#include <sys/types.h>

#include <atomic>
#include <future>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "usb_adapters.h"

namespace fpv {

class Card;

// The Wi-Fi channels a camera can be on (now_link's: 5 GHz, 20 MHz wide; in its 1500 kbit/s mode 10, which one at 20 does not hear)
inline constexpr int kCameraChannels[] = {36, 40, 44, 48, 52, 56, 60, 64, 100, 104, 108, 112, 116, 120, 124, 128, 132, 136, 140, 144, 149, 153, 157, 161, 165};

// The camera's key, kept in a file only its owner can read. typed: the camera's passphrase (8 to 63 printable ASCII
// characters, made into the key as waybeam-now's docs/DISTRIBUTION.md says) or the key itself (32 hex digits)
std::string link_key(const std::string &typed); // "": neither
std::string save_link_key(const std::string &typed); // "": saved, else why not
void forget_link_key();
bool has_link_key();

class LinkProcess {
public:
  struct Config {
    int camera = 0, channel = 0; // its link id and Wi-Fi channel
    int width = 20;              // ... in MHz: 20 or 10 (an adapter without 10 runs at 20 all the same)
    bool retransmit = true;      // false: nothing is sent at all (now_link --mute)
    int tx_qdb = 0;              // the transmit power, in quarter dB under the chip's own (0: that)
    int adapters = 2;            // at most: one the link's, the second, a USB one, only receives (now_link --ear)
    std::string tx_port;         // the link's, where it is plugged in (Plugged::place; kCardPlace: `card`); "": none chosen
    Card *card = nullptr;        // carries it where it is the one chosen, or no USB adapter is plugged in; null: it does not
    bool operator==(const Config &) const = default;
  };
  // What now_link last said, less than half a second ago (else all unknown)
  struct Live {
    bool known = false;
    bool up = false;                                   // both ways: the camera hears this ground
    bool one_way = false;                              // video comes that the camera sent without hearing back, within the last 3 s
    std::string key;                                   // whose the camera holds: "ours", "other", "none", "" unknown
    bool other_ground = false;                         // the camera is linked to another one
    bool second = false;                               // the second adapter receives too
    int channel = 0, moving_to = 0;                    // where the link is; a move or a change of width under way (0: none)
    int width = 20;                                    // MHz, in use now
    bool has_10 = false;                               // the adapter can do 10 too
    int width_failed = 0;                              // the last change of it, by now_link's count, did not come about: back as it was; 0: none, or it did
    bool commands = false;                             // the camera takes some: both ways, the same key
    std::string quality;                               // the camera's, as quality() takes it; "" unknown
    // The camera's settings, as setting() names them (waybeam-now's docs/ARCHITECTURE.md, wbn_set); empty: it does not say them
    std::map<std::string, std::string> settings;
    std::optional<double> received, lost, repaired, rssi; // video packets a second; % of frames; % of packets; dBm
  };

  struct Camera {
    int id, channel, width, rssi;
    std::string key;   // as Live::key
    bool other_ground; // linked to another viewer
  };
  struct Scan {
    bool running = false, done = false;
    int step = 0, steps = 0;
    std::vector<Camera> found;
    double at = 0;         // when it was done (steady_s)
    std::vector<int> busy; // % of the time something was on each of kCameraChannels, a camera's video too; -1: no reading
  };

  LinkProcess(Config c, std::string video_out);
  ~LinkProcess();
  LinkProcess(const LinkProcess &) = delete;
  LinkProcess &operator=(const LinkProcess &) = delete;
  void set(const Config &c); // only another power: the link goes on; else started again with it
  void restart() { _runs.adapters = 0, _next = _card_from = 0; } // (with a new key; on another adapter)
  void scan();                              // every channel for cameras, at 20 and then at 10 MHz: about 8 s, no picture meanwhile, nothing sent
  const Scan &scanned() const { return _scan; } // the last scan
  // Commands to the camera, which keeps them (Live::commands: when it takes them; Live says what came of them)
  // "1500" is at 10 MHz: to it and from it both ends change together, as for a move
  // Neither while a setting is asked for: they stop the picture a new transmit power is tried by
  void quality(const std::string &q) { if (!busy()) ask("POST /mode?kbps=" + q); } // "auto", "auto60" or kbit/s: "1500", "4000", "8000", "12000"
  void move(int channel) { if (!busy()) ask("POST /jump?channel=" + std::to_string(channel)); } // both ends; back by themselves where it does not hold
  // One of the camera's settings: "fec", "on". One at a time: until busy() is over, another is not taken. A new transmit
  // power ("txpwr_qdb") is on trial: the camera goes back to the old one after 20 s unless it is told to keep it, which
  // this does once the link and the picture have been good for 10 s. "auto", where it says "txpwr_auto": at once, no trial
  void setting(const std::string &name, const std::string &value);
  bool busy() const { return _ask.n > 0; }
  const std::string &said() const { return _said; } // what becomes of it, or became of the last one; "": nothing to say
  int channel() const { return _want.channel; } // (both follow a change that held)
  int width() const { return _want.width; }
  // Often, on the thread that made it (the child ends with that thread). There is a picture now; most of it is undamaged
  void tick(bool picture, bool clean);
  // Often, in place of tick(), for a viewer that is to end: it is asked to, and true once all it used is free again (a card some seconds
  // later: back with Wi-Fi). With tick() again it starts again
  bool let_go();
  Live live() const;
  // It runs, on all it was to use (Config::adapters 1: another USB adapter is free)
  bool alone() const { return _runs.adapters == 1 && !port().empty(); }
  bool on_card() const { return _on; } // it runs on the computer's own card, which is its until this is false again
  bool for_card() const { return _on_port == kCardPlace; } // the card was the one to use when it last started or tried to
  // The USB adapters there were when it last started or tried to (looked: it has), or found another to help it, and the port of the one it runs on
  // (Plugged::place or kCardPlace; "" while it does not, or is on its way to another)
  const std::vector<Plugged> &adapters() const { return _there; }
  bool looked() const { return _looked; }
  std::string port() const { return (_pid > 0 || _on) && !_asked ? _on_port : ""; }
  const std::string &problem() const { return _problem; }     // why it does not run; "" nothing wrong

private:
  void read_live();
  void read_scan();
  void help(double now);
  void follow_setting(bool picture, bool clean);
  std::string ask(const std::string &request) const; // now_link's web page on this PC: "GET /scan"; "" no answer
  void found(const std::vector<Plugged> &there);
  void start(const std::vector<Plugged> &there);
  void ask_to_end(double now); // (once)
  void reap(double now);       // it has ended?
  void ended(const std::string &why); // (why: where it was not asked to)

  std::atomic<bool> _stop{false}; // (the end: a switch to USB 3 is not waited for)
  std::atomic<bool> _help_stop{false}; // (nor by help(), once the link it was for has ended)
  Config _want, _runs;
  std::string _video, _live_name, _dir;
  int _live_fd = -1;
  std::string _camera_only;                   // (from _finding, where that finds none: the model of one for the camera only)
  std::future<std::vector<Plugged>> _finding; // the adapters, on a thread of its own: a switch to USB 3 takes a moment
  bool _usb2 = false;                         // an 8812BU stayed at USB 2 after a switch: used as it is, until it is unplugged
  pid_t _pid = -1;
  Card *_on = nullptr;       // in place of the child: the card has it
  double _card_from = 0;     // not on the card before this
  std::vector<Plugged> _there;
  bool _looked = false;
  std::string _on_port; // of the last start, or try (port(): while it runs)
  bool _asked = false, _first = true; // asked to end; not started before
  double _started = 0, _asked_at = 0, _next = 0;
  std::string _problem;
  Live _live;
  double _live_at = 0, _one_way_at = 0;
  int _port = 0; // of its web page
  // A second adapter while the link runs without one (help()): the look for it, the next one, and how long after one it was
  // told to use; those that stayed at USB 2 after a switch are used so, until they are unplugged
  struct Look {
    std::vector<Plugged> there;
    std::vector<std::string> stayed; // the 8812BUs still at USB 2 after a switch, by place()
  };
  std::future<Look> _helper;
  double _help_next = 0, _help_wait = 0;
  std::vector<std::string> _help_usb2;
  std::string _help_at, _help_none; // usb_devices() at the last look, and when there was no other adapter: not looked again before it changes
  Scan _scan;
  int _scan_seq = 0; // now_link's number of the last scan read
  struct { // a setting asked for: now_link's number of it (0: none), what it was
    int n = 0;
    std::string name, value;
    bool seen = false, trying = false, lower = false; // the camera has it; the power is on trial; lower than the one before
    double at = 0, good = 0; // asked, or the trial begun; the link and the picture good since
  } _ask;
  std::string _said;
};

} // namespace fpv
