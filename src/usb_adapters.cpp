// SPDX-License-Identifier: GPL-2.0-only
#include "usb_adapters.h"

#include <dirent.h>
#include <libusb.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <thread>
#include <tuple>

#include "capabilities.h" // (waybeam-now's)
#include "session.h"
#include "usbmode.h"

namespace fpv {

namespace {

const char *bu_model(uint16_t vid, uint16_t pid) { return wsdr::realtek_pid(vid, pid) == wsdr::kPid8812bu ? "RTL8812BU" : ""; }
static_assert(wsdr::kPidMt7921 == 0x7961 && wsdr::kPid8812bu == 0xb812); // (Plugged::chip)
const char *mt_model(uint16_t vid, uint16_t pid) { return vid == 0x0e8d && pid == 0x7961 ? "MT7921AU" : ""; }
const char *cu_model(uint16_t vid, uint16_t pid) { return wsdr::realtek_pid(vid, pid) == wsdr::kPid8812cu ? "RTL8812CU" : ""; }

std::vector<Plugged> plugged(const char *(*model)(uint16_t vid, uint16_t pid), bool check_open) {
  std::vector<Plugged> v;
  libusb_context *ctx = nullptr;
  if (libusb_init(&ctx) != 0)
    return v;
  libusb_device **list = nullptr;
  const ssize_t n = libusb_get_device_list(ctx, &list);
  for (ssize_t i = 0; i < n; i++) {
    libusb_device_descriptor d;
    if (libusb_get_device_descriptor(list[i], &d) != 0 || !*model(d.idVendor, d.idProduct))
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
                 libusb_get_device_speed(list[i]) >= LIBUSB_SPEED_SUPER, can_open, model(d.idVendor, d.idProduct)});
  }
  libusb_free_device_list(list, 1);
  libusb_exit(ctx);
  return v;
}

} // namespace

std::string usb_devices() {
  std::vector<std::string> v;
  if (DIR *d = opendir("/sys/bus/usb/devices")) {
    while (const dirent *e = readdir(d))
      if (e->d_name[0] != '.')
        v.push_back(e->d_name + (":" + std::to_string(e->d_ino))); // (another number when it is plugged in again)
    closedir(d);
  }
  std::sort(v.begin(), v.end());
  std::string s;
  for (const std::string &e : v)
    s += e + " ";
  return s;
}

const char *digital_model(uint16_t vid, uint16_t pid) {
  const now::KnownAdapter *a = now::known_adapter(vid, pid);
  return !a ? bu_model(vid, pid) : a->camera_only ? "" : a->model;
}

std::vector<Plugged> plugged_8812bus(bool check_open) { return plugged(bu_model, check_open); }
std::vector<Plugged> plugged_analog(bool check_open) {
  std::vector<Plugged> v = plugged_8812bus(check_open), mt = plugged(mt_model, check_open);
  v.insert(v.end(), mt.begin(), mt.end());
  return v;
}
std::vector<Plugged> plugged_8812cus(bool check_open) { return plugged(cu_model, check_open); }
std::vector<Plugged> plugged_digital(bool check_open) { return plugged(digital_model, check_open); }
std::string plugged_camera_only() {
  const std::vector<Plugged> v = plugged([](uint16_t vid, uint16_t pid) {
    const now::KnownAdapter *a = now::known_adapter(vid, pid);
    return a && a->camera_only ? a->model : "";
  }, false);
  return v.empty() ? "" : v[0].model;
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

const Plugged *helper_adapter(const std::vector<Plugged> &there, const std::string &link) {
  const Plugged *best = nullptr;
  for (const Plugged &p : there)
    if (p.can_open && p.place() != link && (!best || (p.usb3 && !best->usb3)))
      best = &p;
  return best;
}

std::vector<Plugged> usb3_8812bus(const std::vector<std::string> &in_use, const std::atomic<bool> &stop) {
  const auto left = [&](bool check_open) {
    std::vector<Plugged> v = plugged_8812bus(check_open);
    std::erase_if(v, [&](const Plugged &a) { return std::count(in_use.begin(), in_use.end(), a.place()) > 0; });
    return v;
  };
  std::vector<Plugged> now = left(true);
  size_t before = static_cast<size_t>(std::count_if(now.begin(), now.end(), [](const Plugged &a) { return a.can_open; }));
  std::vector<Plugged> asked;
  std::vector<std::string> tried; // (once each: it may come back at USB 2)
  const auto ask = [&](const Plugged &a) {
    if (!a.usb3 && std::count(tried.begin(), tried.end(), a.place()) == 0) {
      tried.push_back(a.place());
      std::string why;
      const wsdr::Usb3Switch sw = wsdr::request_usb3(wsdr::kPid8812bu, a.bus, a.port, &why, true);
      std::fprintf(stderr, "8812BU on bus %d port %s at USB 2: switch to USB 3 %s%s%s\n", a.bus, a.port.c_str(),
                   wsdr::usb3_switch_name(sw), why.empty() ? "" : ": ", why.c_str());
      if (sw == wsdr::Usb3Switch::Requested)
        asked.push_back(a);
    }
  };
  for (const Plugged &a : now)
    if (a.can_open) // (one just plugged in may not be yet: below)
      ask(a);
  if (!asked.empty()) { // (back once each asked one is gone from where it was, as many as before, all openable: up to 8 s)
    for (int i = 0; i < 40 && !stop; i++) {
      std::this_thread::sleep_for(std::chrono::milliseconds(200));
      now = left(true);
      for (const Plugged &a : now) // (one that came, or can be opened, meanwhile: two are seldom back at the same moment)
        if (const size_t n = asked.size(); a.can_open)
          ask(a), before += asked.size() - n;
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
  std::sort(now.begin(), now.end(), [](const Plugged &a, const Plugged &b) { return std::tie(a.bus, a.port) < std::tie(b.bus, b.port); });
  return now;
}

std::vector<Plugged> analog_adapters(const std::vector<std::string> &in_use, const std::atomic<bool> &stop) {
  std::vector<Plugged> v = usb3_8812bus(in_use, stop), mt = plugged(mt_model, true);
  std::erase_if(mt, [&](const Plugged &a) { return std::count(in_use.begin(), in_use.end(), a.place()) > 0; });
  std::sort(mt.begin(), mt.end(), [](const Plugged &a, const Plugged &b) { return std::tie(a.bus, a.port) < std::tie(b.bus, b.port); });
  for (const Plugged &a : mt)
    if (!a.usb3)
      std::fprintf(stderr, "MT7921AU on bus %d port %s: USB 2 (a USB 2 port or cable? too slow for analog: no picture)\n", a.bus, a.port.c_str());
  v.insert(v.end(), mt.begin(), mt.end());
  return v;
}

} // namespace fpv
