// SPDX-License-Identifier: GPL-2.0-only
// waybeam-sdr's Session, for a PCIe card: what its 8822C stream (stream_cu.cpp) takes of one.
#pragma once
#include "PcieDma88xx.h"
#include "PcieTransport.h"
#include "rtlreg.h"

namespace wsdr {
class Session {
public:
  // (Reg's handle is the transport: rtlreg.cpp's control transfers go to pcie_transfer, main.cpp. 4 bytes a time: a
  // register's worth)
  explicit Session(devourer::PcieTransport &t) : _t(t), _r(reinterpret_cast<libusb_device_handle *>(&t), true) { _r.set_cap(4); }
  Reg &reg() { return _r; }
  devourer::PcieTransport *handle() { return &_t; }
  void *context() { return nullptr; }

private:
  devourer::PcieTransport &_t;
  Reg _r;
};
} // namespace wsdr
