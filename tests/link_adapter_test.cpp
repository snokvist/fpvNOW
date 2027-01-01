// SPDX-License-Identifier: GPL-2.0-only
// digital_model: what the digital link can use. link_adapter: the adapter it transmits with: the one chosen where it can be used, else the first at USB 3.
#include <cstdio>
#include <string>

#include "../src/usb_adapters.h"

namespace {

int bad = 0;
void check(const char *what, const std::vector<fpv::Plugged> &there, const std::string &chosen, const std::string &want) {
  const fpv::Plugged *p = fpv::link_adapter(there, chosen);
  const std::string got = p ? p->place() : "none";
  std::printf("%s %s: %s\n", got == want ? "ok  " : "FAIL", what, got.c_str());
  bad += got != want;
}

fpv::Plugged at(int bus, const char *port, bool usb3, bool can_open = true) { return {bus, 1, 0x0bda, 0xb812, port, usb3, can_open, ""}; }

void model(uint16_t vid, uint16_t pid, const std::string &want) {
  const std::string got = fpv::digital_model(vid, pid);
  std::printf("%s %04x:%04x: %s\n", got == want ? "ok  " : "FAIL", vid, pid, got.empty() ? "none" : got.c_str());
  bad += got != want;
}

} // namespace

int main() {
  const std::vector<fpv::Plugged> two{at(4, "1", true), at(2, "1.2", true)};
  check("none chosen: the first", two, "", "4-1");
  check("the first chosen", two, "4-1", "4-1");
  check("the other chosen", two, "2-1.2", "2-1.2");
  check("the one chosen is not there", two, "6-1", "4-1");
  const std::vector<fpv::Plugged> mixed{at(1, "1", false), at(4, "1", true)};
  check("none chosen: USB 3 first", mixed, "", "4-1");
  check("one at USB 2 chosen", mixed, "1-1", "1-1");
  check("the one chosen cannot be opened", {at(4, "1", true, false), at(2, "1", true)}, "4-1", "2-1");
  check("only one at USB 2", {at(1, "1", false)}, "", "1-1");
  check("none can be opened", {at(4, "1", true, false)}, "4-1", "none");
  check("none there", {}, "4-1", "none");
  const auto helper = [](const char *what, const std::vector<fpv::Plugged> &there, const std::string &link, const std::string &want) {
    const fpv::Plugged *p = fpv::helper_adapter(there, link);
    const std::string got = p ? p->place() : "none";
    std::printf("%s helper, %s: %s\n", got == want ? "ok  " : "FAIL", what, got.c_str());
    bad += got != want;
  };
  helper("the other one", two, "4-1", "2-1.2");
  helper("the link's alone", {at(4, "1", true)}, "4-1", "none");
  helper("USB 3 first", {at(1, "1", false), at(4, "1", true), at(8, "1", true)}, "4-1", "8-1");
  helper("at USB 2", mixed, "4-1", "1-1");
  helper("not to be opened yet", {at(4, "1", true), at(8, "1", true, false)}, "4-1", "none");
  helper("the link on the card", {at(4, "1", true)}, fpv::kCardPlace, "4-1");
  model(0x0bda, 0xb812, "RTL8812BU");
  model(0x0bda, 0xc812, "RTL8812CU");
  model(0x0e8d, 0x7612, "MT7612U");
  model(0x2357, 0x0115, "RTL8812BU"); // (waybeam-sdr's list has it, waybeam-now's not)
  model(0x0411, 0x03d0, "RTL8812BU"); // (as that one: Buffalo's, ASUS's, Linksys's)
  model(0x0b05, 0x19aa, "RTL8812BU");
  model(0x13b1, 0x0045, "RTL8812BU");
  model(0x0bda, 0xf72b, "");           // (an RTL8733BU: for the camera only)
  model(0x0e8d, 0x7961, "");           // (an MT7921AU: analog only)
  model(0x0bda, 0x8153, "");           // (a Realtek network adapter, no radio)
  return bad ? 1 : 0;
}
