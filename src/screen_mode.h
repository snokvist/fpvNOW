// SPDX-License-Identifier: GPL-2.0-only
// The screen's size and rate, chosen in the menu where fpvNOW has the screen to itself (a small board with no desktop: elsewhere the system sets
// them, and the menu has none of this). A new one is on trial: the one before comes back by itself unless it is kept, so a screen that stays dark
// needs no other way in. No screen in here: whoever has it gives its modes and sets them.
#pragma once
#include <algorithm>
#include <cmath>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace fpv {

struct ScreenMode {
  int w = 0, h = 0; // (0: by itself)
  double hz = 0;
  bool now = false; // it is on
  bool same(const ScreenMode &o) const { return w == o.w && h == o.h && std::lround(hz) == std::lround(o.hz); }
  std::string name() const { return w == 0 ? "Auto" : std::to_string(w) + "x" + std::to_string(h) + ", " + std::to_string(std::lround(hz)) + " Hz"; }
};

class ScreenModes {
public:
  static constexpr double kTrial = 15; // s
  static constexpr size_t kMost = 11;  // in the list, Auto too
  // chosen: Settings' (kept is told when another one is); ask: what there is (none: not ours to set); set: false: refused, and the screen is as it was
  ScreenModes(ScreenMode chosen, std::function<std::vector<ScreenMode>()> ask, std::function<bool(const ScreenMode &)> set, std::function<void(const ScreenMode &)> kept)
      : _saved(chosen), _ask(std::move(ask)), _set(std::move(set)), _kept(std::move(kept)) {}
  // The start: the one chosen, else (another screen) by itself
  void begin() {
    _chosen = _saved;
    if (_chosen.w > 0 && !_set(_chosen))
      _chosen = {}, _set(_chosen);
    look();
  }
  // Another screen, or only now it has said what it can: its list, and the one chosen where it has it
  void again() {
    _refused.clear();
    if (trial())
      look();
    else
      begin();
  }
  bool any() const { return !_all.empty(); }
  const std::vector<ScreenMode> &list() const { return _list; } // Auto first
  int at() const { // the one that is on, or on trial, in the list
    const ScreenMode &is = trial() ? _new : _chosen;
    for (size_t i = 0; i < _list.size(); i++)
      if (_list[i].same(is))
        return static_cast<int>(i);
    return static_cast<int>(_list.size()); // (none of them)
  }
  void pick(int i, double t) {
    const ScreenMode m = _list.at(static_cast<size_t>(i));
    if (m.same(trial() ? _new : _chosen))
      return;
    _refused = _set(m) ? "" : m.name() + " did not work";
    if (_refused.empty())
      _new = m, _until = t + kTrial, look();
  }
  void keep() {
    if (trial())
      _until = 0, _saved = _chosen = _new, _kept(_saved);
  }
  bool tick(double t) { // often: true: the one before is back
    if (!trial() || t < _until)
      return false;
    _until = 0;
    if (!_set(_chosen))
      _chosen = {}, _set(_chosen);
    look();
    return true;
  }
  bool trial() const { return _until > 0; }
  int left(double t) const { return std::max(0, static_cast<int>(std::ceil(_until - t))); }
  std::string words(double t) const {
    if (trial())
      return "Keep it? Else the one before is back in " + std::to_string(left(t)) + " s";
    const ScreenMode is = now();
    return !_refused.empty() ? _refused : (is.w > 0 && _chosen.w == 0 ? "Now " + is.name() + ". " : std::string()) + "50 or 100 Hz suit PAL, 60 or 120 NTSC";
  }

  // What the list has of them: Auto, then the largest first; of each size the fastest, and the ones that fit PAL and NTSC (all have too many
  // for a list); the one that is on in any case
  static std::vector<ScreenMode> offered(std::vector<ScreenMode> all, const ScreenMode &now) {
    std::stable_sort(all.begin(), all.end(), [](const ScreenMode &a, const ScreenMode &b) {
      return a.w * a.h != b.w * b.h ? a.w * a.h > b.w * b.h : a.w != b.w ? a.w > b.w : a.hz > b.hz;
    });
    std::vector<ScreenMode> to{{}};
    for (const ScreenMode &m : all) {
      const long hz = std::lround(m.hz);
      const bool first = to.back().w != m.w || to.back().h != m.h, fits = hz == 50 || hz == 60 || hz == 100 || hz == 120;
      if (m.same(now) || (hz >= 50 && (first || fits) && !to.back().same(m) && to.size() < kMost - 1))
        if (!to.back().same(m))
          to.push_back(m);
    }
    return to;
  }

private:
  void look() { _all = _ask(), _list = offered(_all, now()); }
  ScreenMode now() const {
    const auto it = std::find_if(_all.begin(), _all.end(), [](const ScreenMode &m) { return m.now; });
    return it == _all.end() ? ScreenMode{} : *it;
  }
  ScreenMode _saved, _chosen, _new; // (_chosen: by itself where this screen does not have the saved one)
  std::function<std::vector<ScreenMode>()> _ask;
  std::function<bool(const ScreenMode &)> _set;
  std::function<void(const ScreenMode &)> _kept;
  std::vector<ScreenMode> _all, _list;
  std::string _refused;
  double _until = 0; // the trial's end; 0: none
};

} // namespace fpv
