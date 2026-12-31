// SPDX-License-Identifier: GPL-2.0-only
#include "card.h"

#include <sys/wait.h>
#include <unistd.h>

#include <cstdio>

#include "aic_card.h"
#include "mt_mode.h"
#include "pci_card.h"

namespace fpv {

// (one: no computer is known with both)
std::unique_ptr<Card> find_card() {
  std::string mt_at;
  if (const std::string mt = mt_card(&mt_at, true); !mt.empty()) // (also another program's, or one not back yet)
    return std::make_unique<MtCard>(mt, mt_at);
  if (const std::string at = PciCard::find(); !at.empty())
    return std::make_unique<PciCard>(at);
  if (AicCard::there())
    return std::make_unique<AicCard>();
  return nullptr;
}

int run_script(const std::string &cmd, const char *tag, const std::function<void(const std::string &)> &line) {
  // (exec: no shell left in fpvNOW's process group for a Ctrl+C to end)
  FILE *p = popen(("exec setsid -w " + std::string(geteuid() == 0 ? "" : "sudo -n ") + cmd + " 2>&1").c_str(), "r");
  if (!p)
    return -1;
  char b[512];
  while (std::fgets(b, sizeof b, p)) {
    std::fprintf(stderr, "%s: %s", tag, b);
    std::string s = b;
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r'))
      s.pop_back();
    if (!s.empty())
      line(s);
  }
  const int status = pclose(p);
  return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

} // namespace fpv
