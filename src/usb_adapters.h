// SPDX-License-Identifier: GPL-2.0-only
// The adapters on USB: those for analog video (RTL8812BUs, each at USB 3, and MT7921AUs), and all that digital video can use.
#pragma once
#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace fpv {

// The 8812BUs plugged in: where each is, whether at USB 3, and (check_open) whether it can be opened yet (udev sets a
// new device's permissions just after it appears)
struct Plugged {
  int bus, devnum;
  uint16_t vid, pid;
  std::string port; // port path: "1", "1.2"
  bool usb3, can_open;
  std::string model; // "RTL8812BU"
  std::string place() const { return std::to_string(bus) + "-" + port; } // "2-1": another one at USB 2 than at USB 3
  uint16_t chip() const { return vid == 0x0e8d && pid == 0x7961 ? 0x7961 : 0xb812; } // of one for analog, as waybeam-sdr's open takes it: kPidMt7921, kPid8812bu
};
std::vector<Plugged> plugged_8812bus(bool check_open = false);
std::vector<Plugged> plugged_analog(bool check_open = false); // ... and the MT7921AUs, after them
std::vector<Plugged> plugged_8812cus(bool check_open = false); // (for ExpressLRS: elrs_listener.h)

inline constexpr const char *kCardPlace = "card"; // the computer's own card, where a place() is chosen

// Those the digital link can use, at USB 2 as well: the ones waybeam-now knows (its capabilities.h), and every 8812BU
// but those for the camera only (an RTL8733BU cannot receive its LDPC-coded video)
std::vector<Plugged> plugged_digital(bool check_open = false);
std::string plugged_camera_only(); // the model of one of those that is plugged in; "": none
std::string usb_devices(); // all that is plugged in, in a form only good to compare: another one after each change. Costs next to nothing; "": unknown
const char *digital_model(uint16_t vid, uint16_t pid); // "RTL8812CU"; "": not one of them

// The one the digital link runs on, and transmits with: the one at `chosen` (a place(); "": none chosen) if it can be
// opened, else the first at USB 3 that can, else the first that can; null: none can
const Plugged *link_adapter(const std::vector<Plugged> &there, const std::string &chosen);
// ... and the one that helps it to receive: not the one at `link` (its place()), at USB 3 first; null: none can
const Plugged *helper_adapter(const std::vector<Plugged> &there, const std::string &link);

// The 8812BUs, by where they are (waybeam-sdr's open takes the bus and the port: two can be on one bus). One at USB 2 (each comes up
// so when plugged in, and gives a fraction of the samples there: a picture with gaps, no colour) is switched to USB 3
// first, as wsdr-studio and the kernel driver do: it re-enumerates on the SuperSpeed side of its port, and stays so
// until it is unplugged. A port or cable without USB 3 brings it back at USB 2. Switched
// even if its chip says it has tried (one that kept its power and fell back to USB 2 says so, and would go to USB 3 in
// the middle of the open). in_use: the places (Plugged::place) of those left alone, not listed; stop: ends the wait.
std::vector<Plugged> usb3_8812bus(const std::vector<std::string> &in_use, const std::atomic<bool> &stop);
// ... and the MT7921AUs after them, so that an 8812BU is RX1 where there is one. They come up at USB 3 by themselves
std::vector<Plugged> analog_adapters(const std::vector<std::string> &in_use, const std::atomic<bool> &stop);

} // namespace fpv
