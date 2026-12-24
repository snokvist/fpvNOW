// SPDX-License-Identifier: GPL-2.0-only
// An RTL8822CE as a receiver for analog video (the Steam Deck's own Wi-Fi card). Nothing confines the memory it writes to
// (no IOMMU), so it is only ever used through devourer's pcie_direct_run.py, which takes it from the kernel driver, runs
// pci_rx on it (both beside fpvnow) and gives it back however that ends: a crash or a kill of fpvNOW too. Needs root or
// passwordless sudo.
#pragma once
#include <atomic>
#include <mutex>
#include <string>
#include <thread>

#include "card.h"

namespace fpv {

struct PciFeed;

class PciCard : public Card {
public:
  static std::string find(); // its PCI address; "": none, or not all that it needs is beside fpvnow
  explicit PciCard(std::string address);
  ~PciCard() override;
  std::string name() const override { return "RTL8822CE"; }
  std::string tag() const override { return "RTL"; }
  bool elrs() const override { return false; } // (half as much of the band as an 8812BU, not tried)
  bool on() const override;
  std::unique_ptr<Adapter> open(int slot, double gain_db, const kp::PictureOpts &opts, Picture &pic) override;
  void want(bool on) override;
  bool settle() override;
  std::string words() const override;
  std::string idle_words() const override { return "Taken from Wi-Fi, not used here"; }

private:
  void run(); // (_run) the runner, from its start to its end: the card is back then
  const std::string _address;
  int _fd = -1;
  PciFeed *_feed = nullptr;
  std::atomic<bool> _running{false}; // the runner is
  bool _stopping = false, _was = false; // asked to end; settle()'s: samples came
  mutable std::mutex _m;
  std::string _said; // the runner's last words, when it did not end well
  std::thread _run;
};

} // namespace fpv
