// SPDX-License-Identifier: GPL-2.0-only
// An RTL8822CE as a receiver for analog video or ExpressLRS, or as the digital link's adapter (the Steam Deck's own Wi-Fi card). Nothing confines the memory it writes to
// (no IOMMU), so it is only ever used through devourer's pcie_direct_run.py, which takes it from the kernel driver, runs
// pci_rx or now_link on it (all beside fpvnow) and gives it back however that ends: a crash or a kill of fpvNOW too. Needs root or
// passwordless sudo.
#pragma once
#include <atomic>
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
  bool on() const override;
  std::unique_ptr<Adapter> open(int slot, double gain_db, const kp::PictureOpts &opts, Picture &pic) override;
  void want(bool on) override;
  bool settle() override;
  std::string words() const override;
  std::string link_adapter() const override { return "pci-direct:" + _address; }
  bool link(const std::vector<std::string> &args) override;
  bool can_link() const override;
  bool linking() const override { return _running && _linking; }

private:
  bool start(const std::string &program); // the runner with it (a shell's words); false: not now
  void run(const std::string &program);   // (_run) the runner, from its start to its end: the card is back then
  const std::string _address;
  int _fd; // the feed's; locked while now_link is to run (kGuard)
  PciFeed *_feed;
  std::atomic<bool> _running{false};   // the runner is
  bool _stopping = false, _was = false; // asked to end; settle()'s: samples came
  bool _linking = false;                // the program is now_link
  bool _fault = false; // the card reached for memory that is not its: never again in this fpvNOW (_run's while _running, as _said)
  std::string _said; // the runner's last words, when it did not end well (_run's while _running, else the window's thread's)
  std::thread _run;
};

} // namespace fpv
