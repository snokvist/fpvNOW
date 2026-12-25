// SPDX-License-Identifier: GPL-2.0-only
// link_adapter: the 8812BU the digital link transmits with: the one chosen where it can be used, else the first at USB 3.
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

fpv::Plugged at(int bus, const char *port, bool usb3, bool can_open = true) { return {bus, 1, 0x0bda, 0xb812, port, usb3, can_open}; }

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
  return bad ? 1 : 0;
}
