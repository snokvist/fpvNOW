// SPDX-License-Identifier: GPL-2.0-only
// The NO SIGNAL card (third_party/fpvdroid-extra) has a letter for all that fpvNOW puts on it: the bands' letters and "CH".
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "../src/settings.h"
#include "../third_party/fpvdroid-extra/no_signal.h"

namespace {

int bad = 0;
std::vector<uint8_t> card(const std::string &words) {
  std::vector<uint8_t> px;
  kp::no_signal_card(px, 720, 576, words);
  return px;
}
// (a letter it does not have is left out: then the card is the same without it)
void has(char c) {
  const bool ok = card(std::string("1") + c + "1") != card("11") && card(std::string("1") + c + "1") != card("1 1");
  std::printf("%s '%c'\n", ok ? "ok  " : "FAIL", c);
  bad += !ok;
}

} // namespace

int main() {
  for (const char c : std::string("CH0123456789"))
    has(c);
  for (const fpv::Band &b : fpv::bands())
    has(b.letter);
  return bad ? 1 : 0;
}
