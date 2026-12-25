// SPDX-License-Identifier: GPL-2.0-only
#include "usb_adapters.h"

#include <libusb.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <thread>

#include "session.h"
#include "usbmode.h"

namespace fpv {

std::vector<Plugged> plugged_8812bus(bool check_open) {
  std::vector<Plugged> v;
  libusb_context *ctx = nullptr;
  if (libusb_init(&ctx) != 0)
    return v;
  libusb_device **list = nullptr;
  const ssize_t n = libusb_get_device_list(ctx, &list);
  for (ssize_t i = 0; i < n; i++) {
    libusb_device_descriptor d;
    if (libusb_get_device_descriptor(list[i], &d) != 0 || wsdr::realtek_pid(d.idVendor, d.idProduct) != wsdr::kPid8812bu)
      continue;
    uint8_t path[8];
    const int k = libusb_get_port_numbers(list[i], path, sizeof path);
    std::string port;
    for (int j = 0; j < k; j++)
      port += (j ? "." : "") + std::to_string(path[j]);
    libusb_device_handle *h = nullptr;
    const bool can_open = !check_open || libusb_open(list[i], &h) == 0;
    if (h)
      libusb_close(h);
    v.push_back({libusb_get_bus_number(list[i]), libusb_get_device_address(list[i]), d.idVendor, d.idProduct, port,
                 libusb_get_device_speed(list[i]) >= LIBUSB_SPEED_SUPER, can_open});
  }
  libusb_free_device_list(list, 1);
  libusb_exit(ctx);
  return v;
}

const Plugged *link_adapter(const std::vector<Plugged> &there, const std::string &chosen) {
  const Plugged *best = nullptr;
  for (const Plugged &p : there) {
    if (!p.can_open)
      continue;
    if (p.place() == chosen)
      return &p;
    if (!best || (p.usb3 && !best->usb3))
      best = &p;
  }
  return best;
}

std::vector<int> adapter_buses(const std::vector<int> &in_use, const std::atomic<bool> &stop) {
  const auto plugged = [&](bool check_open) {
    std::vector<Plugged> v = plugged_8812bus(check_open);
    std::erase_if(v, [&](const Plugged &a) { return std::count(in_use.begin(), in_use.end(), a.bus) > 0; });
    return v;
  };
  std::vector<Plugged> now = plugged(false);
  const size_t before = now.size();
  std::vector<Plugged> asked;
  for (const Plugged &a : now)
    if (!a.usb3) {
      std::string why;
      const wsdr::Usb3Switch sw = wsdr::request_usb3(wsdr::kPid8812bu, a.bus, a.port, &why, true);
      std::fprintf(stderr, "8812BU on bus %d port %s at USB 2: switch to USB 3 %s%s%s\n", a.bus, a.port.c_str(),
                   wsdr::usb3_switch_name(sw), why.empty() ? "" : ": ", why.c_str());
      if (sw == wsdr::Usb3Switch::Requested)
        asked.push_back(a);
    }
  if (!asked.empty()) { // (back once each asked one is gone from where it was, as many as before, all openable: up to 8 s)
    for (int i = 0; i < 40 && !stop; i++) {
      std::this_thread::sleep_for(std::chrono::milliseconds(200));
      now = plugged(true);
      const bool gone = std::none_of(asked.begin(), asked.end(), [&](const Plugged &a) {
        return std::any_of(now.begin(), now.end(), [&](const Plugged &b) { return b.bus == a.bus && b.devnum == a.devnum; });
      });
      if (gone && now.size() >= before && std::all_of(now.begin(), now.end(), [](const Plugged &b) { return b.can_open; }))
        break;
    }
    for (const Plugged &b : now)
      std::fprintf(stderr, "8812BU on bus %d port %s: %s\n", b.bus, b.port.c_str(),
                   b.usb3 ? "USB 3" : "USB 2 (a USB 2 port or cable? too slow for analog: no picture)");
  }
  std::vector<int> buses;
  for (const Plugged &b : now)
    buses.push_back(b.bus);
  std::sort(buses.begin(), buses.end());
  return buses;
}

} // namespace fpv
