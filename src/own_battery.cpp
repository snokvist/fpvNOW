// SPDX-License-Identifier: GPL-2.0-only
#include "own_battery.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>

namespace fpv {

const Figure &OwnBattery::low(double now) {
  if (now < _next)
    return _low;
  _next = now + 10, _low = {};
  const auto says = [](const std::filesystem::path &file) {
    std::string s;
    std::getline(std::ifstream(file), s);
    return s;
  };
  std::error_code ec;
  for (std::filesystem::directory_iterator it(_sys + "power_supply", ec), end; !ec && it != end; it.increment(ec)) {
    const auto &at = it->path();
    if (says(at / "type") != "Battery" || says(at / "scope") == "Device" || says(at / "status") != "Discharging") // (Device: a mouse's, a gamepad's)
      continue;
    const std::string full = says(at / "capacity"), name = says(_sys + "dmi/id/product_name"); // (a Steam Deck LCD, OLED)
    if (const int n = std::atoi(full.c_str()); !full.empty() && n <= 20)
      _low = {(name == "Jupiter" || name == "Galileo" ? "DECK " : "PC ") + std::to_string(n) + "%", n <= 10 ? 2 : 1};
  }
  return _low;
}

} // namespace fpv
