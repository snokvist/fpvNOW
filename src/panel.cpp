// SPDX-License-Identifier: GPL-2.0-only
#include "panel.h"

#include <fcntl.h>
#include <linux/gpio.h>
#include <linux/input-event-codes.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <cstdio>
#include <cstring>
#include <iterator>
#include <string>

namespace fpv {

namespace {

// By the names that the board's device tree gives its header's pins (which direction is which: pressed and watched, for waybeam-hub)
constexpr struct {
  const char *name;
  uint16_t pad; // a gamepad's button, 0: none of them, but
  unsigned key; // ... this key
} kPins[] = {{"PIN_16", BTN_DPAD_UP, 0}, {"PIN_18", BTN_DPAD_DOWN, 0}, {"PIN_13", BTN_EAST, 0}, {"PIN_40", BTN_SOUTH, 0},
             {"PIN_11", BTN_SOUTH, 0},   {"PIN_38", BTN_START, 0},     {"PIN_32", 0, KEY_R}};
constexpr unsigned kN = std::size(kPins);

} // namespace

Panel::Panel() {
  for (int c = 0; c < 16 && _fd < 0; c++) { // (all of them are on one chip)
    const int chip = open(("/dev/gpiochip" + std::to_string(c)).c_str(), O_RDWR | O_CLOEXEC);
    if (chip < 0)
      continue;
    gpiochip_info info{};
    gpio_v2_line_request r{};
    unsigned found = 0;
    if (ioctl(chip, GPIO_GET_CHIPINFO_IOCTL, &info) == 0)
      for (uint32_t i = 0; i < info.lines; i++) {
        gpio_v2_line_info l{};
        l.offset = i;
        if (ioctl(chip, GPIO_V2_GET_LINEINFO_IOCTL, &l) != 0)
          continue;
        for (unsigned k = 0; k < kN; k++)
          if (!std::strcmp(l.name, kPins[k].name) && !(l.flags & GPIO_V2_LINE_FLAG_USED))
            r.offsets[k] = i, found |= 1u << k;
      }
    if (found == (1u << kN) - 1) {
      // (Not the kernel's own debouncing: Rockchip's 6.1 switches the clock of it off, and the pins are dead until a restart.)
      // Pressed is high. Pulled down: a board without the panel has nothing on these pins, and would press by itself
      r.num_lines = kN;
      r.config.flags = GPIO_V2_LINE_FLAG_INPUT | GPIO_V2_LINE_FLAG_EDGE_RISING | GPIO_V2_LINE_FLAG_EDGE_FALLING | GPIO_V2_LINE_FLAG_BIAS_PULL_DOWN;
      std::strcpy(r.consumer, "fpvnow");
      if (ioctl(chip, GPIO_V2_GET_LINE_IOCTL, &r) == 0)
        _fd = r.fd, fcntl(_fd, F_SETFL, O_NONBLOCK);
      else
        std::perror("front panel");
    }
    close(chip);
  }
}

Panel::~Panel() {
  if (_fd >= 0)
    close(_fd);
}

std::vector<unsigned> Panel::read(double now) {
  std::vector<unsigned> keys;
  if (_fd < 0)
    return keys;
  // The events say only that something happened: the levels are asked for (this board tells of a release as of a press)
  gpio_v2_line_event e[16];
  while (::read(_fd, e, sizeof e) > 0) {
  }
  gpio_v2_line_values v{0, (1u << kN) - 1};
  if (ioctl(_fd, GPIO_V2_LINE_GET_VALUES_IOCTL, &v) != 0)
    return keys;
  for (unsigned k = 0; k < kN; k++) {
    const bool on = v.bits >> k & 1;
    if (on == (_down >> k & 1) || now < _rest[k]) // (bouncing: looked at again the next time)
      continue;
    _rest[k] = now + 0.02, _down ^= uint64_t{1} << k;
    if (kPins[k].pad) {
      input_event b{};
      b.type = EV_KEY, b.code = kPins[k].pad, b.value = on;
      _keys.event(b, now, keys);
    } else if (on) {
      keys.push_back(kPins[k].key);
    }
  }
  _keys.held(now, keys);
  return keys;
}

} // namespace fpv
