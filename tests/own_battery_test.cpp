// SPDX-License-Identifier: GPL-2.0-only
// This computer's own battery (src/own_battery.h), read from a made-up /sys/class: said when low and not on the charger; a mouse's is not it.
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>

#include "../src/own_battery.h"

int main() {
  char dir[] = "/tmp/fpvnow-battery-XXXXXX";
  if (!mkdtemp(dir))
    return 1;
  const std::string sys = std::string(dir) + "/";
  const auto put = [&](const std::string &file, const std::string &words) {
    std::filesystem::create_directories(std::filesystem::path(sys + file).parent_path());
    std::ofstream(sys + file) << words << "\n";
  };
  int failed = 0;
  double t = 100;
  const auto says = [&](const char *capacity, const char *status, const fpv::Figure &want, const char *what) {
    put("power_supply/BAT1/capacity", capacity), put("power_supply/BAT1/status", status);
    fpv::OwnBattery b(sys);
    if (!(b.low(t += 20) == want))
      failed++, std::printf("FAIL %s\n", what);
  };
  if (!fpv::OwnBattery(sys).low(t).text.empty())
    failed++, std::printf("FAIL none there\n");
  put("dmi/id/product_name", "Galileo"), put("power_supply/BAT1/type", "Battery");
  put("power_supply/hid/type", "Battery"), put("power_supply/hid/scope", "Device"), put("power_supply/hid/capacity", "5"), put("power_supply/hid/status", "Discharging");
  says("21", "Discharging", {}, "enough");
  says("20", "Discharging", {"DECK 20%", 1}, "low");
  says("10", "Discharging", {"DECK 10%", 2}, "badly low");
  says("10", "Charging", {}, "on the charger");
  put("dmi/id/product_name", "A laptop");
  says("9", "Discharging", {"PC 9%", 2}, "another computer");
  put("power_supply/BAT0/type", "Battery"), put("power_supply/BAT0/capacity", "97"), put("power_supply/BAT0/status", "Not charging");
  says("6", "Discharging", {}, "one of two is empty");
  std::filesystem::remove_all(dir);
  return failed ? 1 : 0;
}
