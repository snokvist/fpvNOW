// SPDX-License-Identifier: GPL-2.0-only
#include "card.h"

#include "mt_mode.h"
#include "pci_card.h"

namespace fpv {

// (one: no computer is known with both)
std::unique_ptr<Card> find_card() {
  if (const std::string mt = mt_card(); !mt.empty())
    return std::make_unique<MtCard>(mt);
  if (const std::string at = PciCard::find(); !at.empty())
    return std::make_unique<PciCard>(at);
  return nullptr;
}

} // namespace fpv
