// SPDX-License-Identifier: GPL-2.0-only
// How long each field (or picture) took to the screen: from the window's reports (Shown), summed up at the end, and
// each one to a CSV file (--log)
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <string>
#include <vector>

#include "window.h"

namespace fpv {

struct Spread {
  std::vector<double> v;
  void add(double x) { v.push_back(x); }
  std::string ms() {
    if (v.empty())
      return "-";
    std::sort(v.begin(), v.end());
    const auto at = [&](double q) { return 1e3 * v[std::min(v.size() - 1, static_cast<size_t>(q * v.size()))]; };
    char b[96];
    std::snprintf(b, sizeof b, "median %5.1f, 90 %% %5.1f, max %5.1f ms", at(0.5), at(0.9), 1e3 * v.back());
    return b;
  }
};

class Timing {
public:
  explicit Timing(const std::string &csv) : _csv(csv.empty() ? nullptr : std::fopen(csv.c_str(), "w")) {
    if (_csv)
      std::fprintf(_csv, "seq,t_first,t_last,t_decoded,t_swapped,t_presented,vsync,zero_copy\n");
  }
  ~Timing() {
    if (_csv)
      std::fclose(_csv);
  }
  Timing(const Timing &) = delete;
  Timing &operator=(const Timing &) = delete;

  // presents: the compositor's records come (else the swaps' are all there is). Those from before `from` are left out
  void shown(const Shown &s, bool presents, double from) {
    if (s.t_first < from)
      return;
    if (_csv && (s.t_presented >= 0 || !presents))
      std::fprintf(_csv, "%llu,%.6f,%.6f,%.6f,%.6f,%.6f,%d,%d\n", static_cast<unsigned long long>(s.seq), s.t_first, s.t_last,
                   s.t_decoded, s.t_swapped, s.t_presented, s.vsync, s.zero_copy);
    if (s.t_presented < 0) { // just swapped: decoded and handed to the compositor
      _drawn++;
      if (_last_seq && s.seq > _last_seq + 1)
        _skipped += s.seq - _last_seq - 1;
      _last_seq = s.seq;
      _decode.add(s.t_decoded - s.t_last);
      _swap.add(s.t_swapped - s.t_last);
      return;
    }
    if (s.t_presented == 0) {
      _discarded++;
      return;
    }
    _shown++;
    _glass.add(s.t_presented - s.t_last);
    _top.add(s.t_presented - s.t_first);
    _recent.push_back(s.t_presented - s.t_last);
    if (_recent.size() > 50)
      _recent.pop_front();
  }
  // The last 50's median delay to the screen (ms); -1: none yet
  double recent_ms() const {
    if (_recent.empty())
      return -1;
    std::vector<double> v(_recent.begin(), _recent.end());
    std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end());
    return 1e3 * v[v.size() / 2];
  }
  void forget_recent() { _recent.clear(); }
  // At the end, to stderr. what: "fields 1234"; one: "line captured" (from its newest ..., from its first ...)
  void report(const std::string &what, const char *one) {
    std::fprintf(stderr, "%s, drawn %llu (after the first 2 s), %llu never drawn (a newer one came first; strips: folded into one draw); the compositor: %llu on the screen, %llu discarded\n",
                 what.c_str(), static_cast<unsigned long long>(_drawn), static_cast<unsigned long long>(_skipped),
                 static_cast<unsigned long long>(_shown), static_cast<unsigned long long>(_discarded));
    std::fprintf(stderr, "from its newest %s:  decoded   %s\n", one, _decode.ms().c_str());
    std::fprintf(stderr, "                                swapped   %s\n", _swap.ms().c_str());
    std::fprintf(stderr, "                                on screen %s\n", _glass.ms().c_str());
    std::fprintf(stderr, "from its first %s:   on screen %s\n", one, _top.ms().c_str());
  }

private:
  FILE *_csv;
  Spread _decode, _swap, _glass, _top;
  uint64_t _drawn = 0, _shown = 0, _discarded = 0, _last_seq = 0, _skipped = 0;
  std::deque<double> _recent;
};

} // namespace fpv
