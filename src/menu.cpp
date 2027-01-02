// SPDX-License-Identifier: GPL-2.0-only
#include "menu.h"

#include <linux/input-event-codes.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <utility>

#include "contour_art.h"
#include "link_process.h"

namespace fpv {

namespace {

const char *kTabs[] = {"Channel", "View", "Picture", "Signal", "ELRS", "Stick line"}; // (those two: with an adapter for it)
const char *kSimTabs[] = {"Sim", "View", "Stick line"};
const char *kDigitalTabs[] = {"Channel", "View", "Signal", "Camera settings", "ELRS", "Stick line"};

// fpvDROID's sizes (dp; MenuView.kt and Widgets.kt)
constexpr float kRailDp = 204, kTabDp = 42, kTabGapDp = 2, kCardGapDp = 12, kRadiusDp = 22, kPagePadDp = 20;
constexpr float kChartRoomDp = 90; // (a lower chart is left out: a window far too low)
constexpr Rgba kChosen{1, 1, 1, 235 / 255.f}, kOnChosen{16 / 255.f, 18 / 255.f, 22 / 255.f, 170 / 255.f}, kGoodOnLight{0, 150 / 255.f, 115 / 255.f, 1}, kDimOnLight{0, 0, 0, 50 / 255.f};
constexpr float kRowDp = 38, kTileDp = 60, kTileGapDp = 8, kScanRowDp = 40;
// The Channel pages: from the page's top to the buttons and to Update; from its foot to the chart's floor; the chart's blocks
constexpr float kTilesAtDp = 50, kScanAtDp = 200, kBaseDp = 31, kCellDp = 22.4f;
constexpr int kCells = 4;
Rgba faded(Rgba c, float part) { return {c.r, c.g, c.b, c.a * part}; }
int bars_for(float snr) { return snr >= 35 ? 4 : snr >= 25 ? 3 : snr >= 15 ? 2 : 1; } // fpvDROID's, one at least: it was found
} // namespace

void Menu::bars(Painter &p, float right, float bottom, float unit, int n, Rgba lit, Rgba dim) {
  if (n <= 0)
    return;
  for (int i = 0; i < 4; i++) {
    const float x1 = right - static_cast<float>(3 - i) * unit * 1.7f;
    p.rect(x1 - unit, bottom - unit * (1.4f + static_cast<float>(i)), unit, unit * (1.4f + static_cast<float>(i)), i < n ? lit : dim, unit * 0.3f);
  }
}

void Menu::segmented(Painter &p, Rect r, const std::vector<std::string> &labels, int selected, std::function<void(int)> pick) {
  const float pad = dp(3), seg = (r.w - 2 * pad) / static_cast<float>(labels.size());
  p.rect(r.x, r.y, r.w, r.h, skin::kFill, r.h / 2);
  if (selected < static_cast<int>(labels.size())) // (else: none of them)
    p.rect(r.x + pad + static_cast<float>(selected) * seg, r.y + pad, seg, r.h - 2 * pad, skin::kWhite, (r.h - 2 * pad) / 2);
  const int px = sp(13.5f);
  for (size_t i = 0; i < labels.size(); i++) {
    const float cx = r.x + pad + (static_cast<float>(i) + 0.5f) * seg;
    p.text(cx - p.width(labels[i], px) / 2, r.y + r.h / 2 + static_cast<float>(px) * 0.36f, labels[i], px,
           static_cast<int>(i) == selected ? skin::kOnLight : skin::kText2);
  }
  _hits.push_back({r, [=, n = labels.size()](float x, float) {
                     const int i = std::clamp(static_cast<int>((x - r.x) / r.w * static_cast<float>(n)), 0, static_cast<int>(n) - 1);
                     if (i != selected)
                       pick(i);
                   }});
  _items.push_back({r, r.h / 2, static_cast<int>(labels.size()), selected, pick});
  _items.back().does = labels.size() == 2 ? "Switch" : "Change";
}

void Menu::hit(Rect r, float radius, std::function<void()> act) {
  _hits.push_back({r, [act](float, float) { act(); }});
  _items.push_back({r, radius, 1, 0, [act](int) { act(); }});
  _items.back().does = "Select";
}

void Menu::ring(Painter &p, Rect r, float radius, bool inside) {
  const float g = dp(3);
  p.outline(r.x - g, r.y - g, r.w + 2 * g, r.h + 2 * g, inside ? skin::kOrange : Rgba{1, 1, 1, 0.85f}, radius + g, std::max(1.f, dp(2)));
}

void Menu::focus(Painter &p, const std::vector<Item> &before) {
  if (_focus >= _page) { // on the same thing as before: a row by its id, else what is in its place; is it gone, on the tabs
    const size_t at = static_cast<size_t>(_focus);
    const Item *was = at < before.size() ? &before[at] : nullptr;
    _focus = kOnTabs;
    if (was && was->id >= 0) {
      for (size_t i = 0; i < _items.size(); i++)
        if (_items[i].id == was->id)
          _focus = static_cast<int>(i);
    } else if (was && at < _items.size() && (_items.size() == before.size() || (_items[at].r.x == was->r.x && _items[at].r.y == was->r.y))) {
      _focus = static_cast<int>(at);
    }
    if (_focus < 0 || _items[static_cast<size_t>(_focus)].n != was->n) // (or its choices changed)
      _inside = _dropped = false;
  }
  if (!_stepping || _focus < 0)
    return;
  const Item &i = _items[static_cast<size_t>(_focus)];
  if (_inside && i.n > 1) {
    if (i.list) // (drop_list's)
      return;
    const float pad = dp(3), seg = (i.r.w - 2 * pad) / static_cast<float>(i.n);
    ring(p, {i.r.x + pad + static_cast<float>(_at) * seg, i.r.y + pad, seg, i.r.h - 2 * pad}, i.r.h / 2 - pad, true);
  } else {
    ring(p, i.r, i.radius, _inside);
  }
}

bool Menu::nav(Nav n, double now, bool sticks) {
  constexpr double kAlone = 15;
  if (open == (n == Nav::Open))
    return false;
  _to_switch = false; // (the mark goes where this takes it)
  if (sticks)
    _by = By::Sticks;
  if (n == Nav::Open)
    return open = _stepping = true, _shut_at = now + kAlone, true;
  if (n == Nav::Close)
    return open = false, true;
  _stepping = true, _typing = nullptr, _key.clear();
  if (_shut_at > 0)
    _shut_at = now + kAlone;
  if (_focus >= static_cast<int>(_items.size()))
    _focus = kOnTabs, _inside = false;
  const int dir = n == Nav::Down ? 1 : -1;
  const auto next = [&](int i, int d, int none) { // the page's from i on that can be had
    for (; i >= _page && i < static_cast<int>(_items.size()); i += d)
      if (!sticks || !_items[static_cast<size_t>(i)].hand)
        return i;
    return none;
  };
  const bool moves = n == Nav::Up || n == Nav::Down;
  if (_inside) {
    const Item i = _items[static_cast<size_t>(_focus)]; // (a copy: what it does may draw on)
    if (moves && i.n == 0)
      return i.pick(-dir), _s.save(), true; // (Up: more)
    if (moves)
      return _at = std::clamp(_at + dir, 0, i.n - 1), true;
    _inside = _dropped = false;
    if (i.n > 0 && n == Nav::Select && (_at != i.selected || i.list)) // (a drop-down's: the same again may count)
      i.pick(_at);
    return true;
  }
  _dropped = false; // (a click had opened it)
  if (_focus == kOnTabs) {
    if (n == Nav::Up && _tab == 0)
      _focus = _page - 1;
    else if (n == Nav::Down && _tab == _tabs - 1)
      _focus = kOnPreview;
    else if (moves)
      go(std::clamp(_tab + dir, 0, _tabs - 1));
    else if (n == Nav::Back)
      open = false;
    else
      _focus = next(_start, 1, kOnTabs); // (none: nothing to set there)
  } else if (n == Nav::Back || (_focus == kOnPreview && n == Nav::Up)) {
    _focus = kOnTabs;
  } else if (_focus == kOnPreview) {
    open = n != Nav::Select;
  } else if (moves && _focus < _page) { // (over the tabs)
    _focus = n == Nav::Up ? std::max(_focus - 1, 0) : _focus + 1 < _page ? _focus + 1 : kOnTabs;
  } else if (moves) {
    _focus = next(_focus + dir, dir, _focus);
  } else {
    const Item i = _items[static_cast<size_t>(_focus)];
    if (sticks && i.hand)
      return true;
    if (i.n == 1)
      i.pick(0);
    else if (i.n == 2 && i.selected < 2 && !i.list)
      i.pick(1 - i.selected);
    else
      _inside = true, _dropped = i.list, _at = i.selected < i.n ? i.selected : 0;
  }
  return true;
}

void Menu::go(int tab) {
  if (tab != _tab)
    _items.resize(static_cast<size_t>(_page)); // (the page's go with it)
  _tab = tab, _start = _page;
}

bool Menu::idle(double now) {
  return _shut_at > 0 && now > _shut_at && nav(Nav::Close, now);
}

void Menu::tick(const MenuState &st, double now) {
  if (const int mode = open ? _s.mode() : -1; mode != _looks)
    _looks = mode, _waits = now;
  if (st.scanning && !starting()) // (not the mode before's, still at it)
    _waits = kLooked;
  const std::array chosen{_s.channel_mhz, _s.camera_id, _s.camera_channel, _s.camera_width};
  if (!open || starting() || _s.simulator || _tab != 0 || !st.ready || chosen != _chosen)
    _waits = std::max(_waits, now), _chosen = chosen;
  else if (now - _waits > 5) // (a picture may take that long to come)
    _waits = kLooked, _a.scan();
}

void Menu::dropdown(Painter &p, Rect r, const std::vector<std::string> &labels, int selected, std::function<void(int)> pick) {
  p.rect(r.x, r.y, r.w, r.h, skin::kFillStrong, r.h / 2);
  const int px = sp(13.5f);
  if (selected < static_cast<int>(labels.size())) // (else: none of them)
    p.text(r.x + dp(16), r.y + r.h / 2 + static_cast<float>(px) * 0.36f, labels[static_cast<size_t>(selected)], px, skin::kText);
  const float n = std::round(dp(5)), cx = std::round(r.x + r.w - dp(20)), top = std::round(r.y + (r.h - n) / 2);
  for (float i = 0; i < n; i++) // (an arrow down)
    p.rect(cx - (n - i), top + i, 2 * (n - i), 1, skin::kText2);
  _hits.push_back({r, [this](float, float) { _dropped = true; }});
  _items.push_back({r, r.h / 2, static_cast<int>(labels.size()), selected, pick, true});
  _items.back().does = "Change";
  if (_dropped)
    _drop = Drop{r, labels, selected, std::move(pick)};
}

void Menu::drop_list(Painter &p, float w, float h) {
  _dropped = _drop.has_value();
  if (!_drop)
    return;
  const Drop &d = *_drop;
  const float pad = dp(4), row = dp(kRowDp), all = row * static_cast<float>(d.labels.size()) + 2 * pad;
  const float under = d.r.y + d.r.h + dp(4), y = under + all < h ? under : d.r.y - dp(4) - all;
  _hits.push_back({{0, 0, w, h}, [](float, float) {}}); // (a click elsewhere only closes it)
  p.rect(d.r.x, y, d.r.w, all, skin::kPanel, dp(14));
  p.rect(d.r.x, y, d.r.w, all, skin::kFillStrong, dp(14));
  p.outline(d.r.x, y, d.r.w, all, skin::kStroke, dp(14), std::max(1.f, dp(1)));
  const int px = sp(13.5f);
  for (size_t i = 0; i < d.labels.size(); i++) {
    const Rect at{d.r.x + pad, y + pad + static_cast<float>(i) * row, d.r.w - 2 * pad, row};
    const bool on = static_cast<int>(i) == d.selected;
    if (on)
      p.rect(at.x, at.y, at.w, at.h, skin::kWhite, dp(11));
    p.text(at.x + dp(12), at.y + at.h / 2 + static_cast<float>(px) * 0.36f, d.labels[i], px, on ? skin::kOnLight : skin::kText);
    if (_inside && static_cast<int>(i) == _at)
      p.outline(at.x, at.y, at.w, at.h, skin::kOrange, dp(11), std::max(1.f, dp(2)));
    _hits.push_back({at, [pick = d.pick, i](float, float) { pick(static_cast<int>(i)); }});
  }
}

void Menu::toggle(Painter &p, Rect r, bool on, std::function<void(bool)> set) {
  p.rect(r.x, r.y, r.w, r.h, on ? skin::kBurnt : skin::kFillStrong, r.h / 2);
  const float k = r.h / 2 - dp(3);
  const float cx = r.x + (on ? r.w - r.h / 2 : r.h / 2);
  p.rect(cx - k, r.y + r.h / 2 - k, 2 * k, 2 * k, {1, 1, 1, 1}, k);
  _hits.push_back({{r.x - dp(8), r.y - dp(8), r.w + dp(16), r.h + dp(16)}, [=](float, float) { set(!on); }});
  _items.push_back({r, r.h / 2, 1, 0, [=](int) { set(!on); }});
  _items.back().does = on ? "Turn off" : "Turn on";
}

// A setting: its title (15 sp) and what it does (12.5 sp, wrapped) on the left, room for its control on the right;
// returns the row's height. A hairline under it but for the last.
float Menu::setting_row(Painter &p, Rect c, float y, const std::string &title, const std::string &detail, float control_w, float pad) {
  const float words_w = c.w - control_w - dp(20);
  const std::vector<std::string> lines = p.wrap(detail, sp(12.5f), words_w);
  const float title_h = dp(20), line_h = dp(17);
  const float h = std::max(dp(40 + 2 * pad), dp(pad) * 2 + title_h + dp(4) + line_h * static_cast<float>(lines.size()));
  float ty = y + (h - (title_h + dp(4) + line_h * static_cast<float>(lines.size()))) / 2;
  p.text(c.x, ty + dp(15), title, sp(15), skin::kText);
  ty += title_h + dp(4);
  for (const std::string &l : lines) {
    p.text(c.x, ty + dp(12.5f), l, sp(12.5f), skin::kText2);
    ty += line_h;
  }
  return h;
}

// ... with its switch, or its choice of some, each `each` wide
float Menu::switch_row(Painter &p, Rect c, float y, const std::string &title, const std::string &detail, bool on, std::function<void(bool)> set, float pad) {
  const float h = setting_row(p, c, y, title, detail, dp(50), pad);
  toggle(p, {c.x + c.w - dp(50), y + (h - dp(30)) / 2, dp(50), dp(30)}, on, std::move(set));
  return h;
}
float Menu::choice_row(Painter &p, Rect c, float y, const std::string &title, const std::string &detail, float each, const std::vector<std::string> &labels, int selected, std::function<void(int)> pick, float pad) {
  const float w = each * static_cast<float>(labels.size()), h = setting_row(p, c, y, title, detail, w, pad);
  segmented(p, {c.x + c.w - w, y + (h - dp(kRowDp)) / 2, w, dp(kRowDp)}, labels, selected, std::move(pick));
  return h;
}
void Menu::divider(Painter &p, Rect c, float y) { p.rect(c.x, y, c.w, std::max(1.f, dp(1)), skin::kStroke); }

Rect Menu::draw(Painter &p, int w, int h, const MenuState &st, double now) {
  const std::vector<Item> before = std::exchange(_items, {});
  if (st.commands) {
    if (_was.camera != st.camera_name)
      _was = {};
    _was.camera = st.camera_name, _was.has_10 = st.has_10;
    if (!st.quality.empty()) // (left out for a moment after a change)
      _was.quality = st.quality;
    if (!st.settings.empty())
      _was.settings = st.settings;
  }
  _marked = _stepping && _focus >= _page && _focus < static_cast<int>(before.size()) ? before[static_cast<size_t>(_focus)].id : -1;
  if (!_stepping)
    _marked = pointed(before);
  _hits.clear(), _drop.reset();
  // a dp: the menu (470 dp high, 760 dp wide at least, as fpvDROID's) fits the window
  _dp = std::clamp(std::min(static_cast<float>(h) / 560.f, static_cast<float>(w) / 820.f), 0.8f, 3.f);
  const float m = dp(16);
  const float total_w = std::min(static_cast<float>(w) - 2 * m, dp(1000));
  const float x0 = (static_cast<float>(w) - total_w) / 2;
  const float top = m + dp(30), bottom = static_cast<float>(h) - m - dp(8.5f); // (under it the key hints)
  const Rect rail{x0, top, dp(kRailDp), bottom - top}, card{rail.x + rail.w + dp(kCardGapDp), top, x0 + total_w - (rail.x + rail.w + dp(kCardGapDp)), bottom - top};
  contours(p, x0, static_cast<float>(w), static_cast<float>(h), rail, card);
  const auto clear = [&](Rect r, float round) { p.rect(r.x, r.y, r.w, r.h, {0, 0, 0, 1}, round); }; // (no line through what is over them)
  // the status line along the top: the prop (its foot behind the rail), then the detail; EXIT (quits the app) at its right end
  {
    const int epx = sp(13);
    const float ew = p.width("EXIT", epx) + 2 * dp(16);
    const Rect e{static_cast<float>(w) - m - ew, dp(8), ew, dp(30)};
    clear(e, e.h / 2);
    p.rect(e.x, e.y, e.w, e.h, skin::kFillStrong, e.h / 2);
    p.outline(e.x, e.y, e.w, e.h, skin::kStroke, e.h / 2, std::max(1.f, dp(1)));
    p.text(e.x + dp(16), e.y + e.h / 2 + static_cast<float>(epx) * 0.36f, "EXIT", epx, skin::kText);
    _hits.push_back({e, [this](float, float) { _a.quit(); }});
    float right = e.x; // (the detail ends before the buttons)
    if (_a.record) { // REC beside it, a red dot in it; while it records STOP and for how long, all of it red
      const bool on = !st.recording.empty();
      const std::string words = on ? "STOP " + st.recording : "REC";
      const float rw = p.width("STOP 00:00", epx) + 2 * dp(16), ww = p.width(words, epx) + (on ? 0 : dp(15));
      const Rect r{e.x - dp(40) - rw, e.y, rw, e.h}; // (EXIT quits at once: not beside it)
      clear(r, r.h / 2);
      p.rect(r.x, r.y, r.w, r.h, on ? skin::kRecord : skin::kFillStrong, r.h / 2);
      p.outline(r.x, r.y, r.w, r.h, skin::kStroke, r.h / 2, std::max(1.f, dp(1)));
      float x = r.x + (r.w - ww) / 2;
      if (!on)
        p.rect(x, r.y + (r.h - dp(9)) / 2, dp(9), dp(9), skin::kRecord, dp(4.5f)), x += dp(15);
      p.text(x, r.y + r.h / 2 + static_cast<float>(epx) * 0.36f, words, epx, skin::kText);
      hit(r, r.h / 2, [this] { record(); });
      right = r.x;
    }
    const float y = m + dp(14);
    const float words_x = x0 + dp(80);
    std::vector<std::string> lines = p.wrap(starting() ? std::string(_s.simulator ? "Starting Sim" : _s.digital ? "Starting digital" : "Starting analog") : st.detail, sp(12.5f), right - words_x - dp(20));
    if (lines.size() > 2) // (room for two; a card's words are whole in its row)
      lines.resize(2), lines[1] += " ...";
    for (const std::string &l : lines)
      if (!l.empty())
        clear({words_x - dp(4), y - dp(lines.size() == 1 ? 14 : 22), p.width(l, sp(12.5f)) + dp(8), dp(lines.size() == 1 ? 19 : 35)}, dp(3));
    for (size_t i = 0; i < lines.size(); i++)
      p.text(words_x, y + dp(lines.size() == 1 ? 0 : i == 0 ? -8.f : 8.f), lines[i], sp(12.5f), skin::kText2);
    if (st.stick_wait > 0) // beside the prop
      p.text(x0 + dp(66), dp(17), std::to_string(st.stick_wait), sp(12.5f), skin::kOrange);
  }
  _s.elrs_page = false; // (page_elrs)
  _tabs = _s.simulator ? 3 : st.elrs_tab ? 6 : 4;
  _tab = std::min(_tab, _tabs - 1);
  if (const int tab = _tab + 10 * _s.mode(); tab != _drawn_tab) {
    if (_focus >= _page) // (its page is another's now)
      _focus = kOnTabs, _inside = false;
    _drawn_tab < 0 ? _wash.opened(now, _tab) : _wash.chosen(now, _tab, tab / 10 != _drawn_tab / 10);
    _drawn_tab = tab, _light = {}, _born.clear();
  }
  _moving = _wash.moving(now);
  _wash.prop(p, x0 + dp(4), dp(2), _dp, now);
  // the rail
  p.rect(rail.x, rail.y, rail.w, rail.h, skin::kPanel, dp(kRadiusDp));
  p.outline(rail.x, rail.y, rail.w, rail.h, skin::kStroke, dp(kRadiusDp), std::max(1.f, dp(1)));
  const float pad = dp(8);
  segmented(p, {rail.x + pad, rail.y + pad, rail.w - 2 * pad, dp(kRowDp)}, {"Analog", "Digital", "Sim"}, _s.mode(), [this](int i) {
    _s.set_mode(i); // (what runs sees it and ends; the other starts)
    _s.save();
    _tab = 0;
  });
  const float tabs_y = rail.y + pad + dp(kRowDp) + pad;
  _wash.mark(p, rail.x + pad, tabs_y, rail.w - 2 * pad, dp(kTabDp), dp(kTabDp) + dp(kTabGapDp), now);
  for (int i = 0; i < _tabs; i++) {
    const Rect t{rail.x + pad, tabs_y + static_cast<float>(i) * (dp(kTabDp) + dp(kTabGapDp)), rail.w - 2 * pad, dp(kTabDp)};
    const char *name = (_s.simulator ? kSimTabs : _s.digital ? kDigitalTabs : kTabs)[i];
    // (the blade pushes the words aside: a font with wide letters less far, they stay in the pill)
    const float aside = std::clamp(t.w - dp(24) - p.width(name, sp(15)), dp(38), dp(46));
    p.text(t.x + dp(14) + _wash.pushed(i, now) * aside, t.y + t.h / 2 + dp(5.5f), name, sp(15), i == _tab ? skin::kText : skin::kText2);
    _hits.push_back({t, [this, i](float, float) { _tab = i; }});
    if (_stepping && _focus == kOnTabs && i == _tab)
      ring(p, {t.x + dp(3), t.y + dp(3), t.w - dp(6), t.h - dp(6)}, t.h / 2 - dp(3), false); // (on its edge: the tabs lie close)
  }
  // the preview at the rail's foot, the picture's shape (a click on it closes the menu)
  const float pw = rail.w - 2 * pad, ph = pw / (_s.wide || _s.digital ? 16.f / 9.f : 4.f / 3.f);
  _preview = {rail.x + pad, rail.y + rail.h - pad - ph, pw, ph};
  p.rect(_preview.x, _preview.y, _preview.w, _preview.h, {0, 0, 0, 1}, preview_radius());
  _hits.push_back({_preview, [this](float, float) { open = false; }});
  if (_stepping && _focus == kOnPreview)
    ring(p, _preview, preview_radius(), false);
  // the card: the chosen tab
  p.rect(card.x, card.y, card.w, card.h, skin::kPanel, dp(kRadiusDp));
  p.outline(card.x, card.y, card.w, card.h, skin::kStroke, dp(kRadiusDp), std::max(1.f, dp(1)));
  const Rect c{card.x + dp(kPagePadDp), card.y + dp(kPagePadDp), card.w - 2 * dp(kPagePadDp), card.h - 2 * dp(kPagePadDp)};
  const size_t rail_hits = _hits.size();
  _page = _start = static_cast<int>(_items.size());
  if (std::exchange(_to_switch, false) && _focus == kOnTabs)
    _focus = _page - 1; // (the rail's last)
  const MenuState none, &shown = starting() ? none : st; // (what the mode before found is not this one's)
  if (_now = now; shown.scanning != _light.on) {
    _light.on = shown.scanning, _light.since = now;
    if (_light.on)
      _born.clear(), _light.at = -1;
  }
  if (_tab == elrs_tab())
    page_elrs(p, c, st);
  else if (_tab == line_tab())
    page_line(p, c, st);
  else switch (_tab) {
  case 0: _s.simulator ? page_sim(p, c, st) : _s.digital ? page_camera_channel(p, c, shown) : page_channel(p, c, shown); break;
  case 1: page_view(p, c, st); break;
  case 2: _s.digital ? page_link(p, c, st) : page_picture(p, c); break;
  default: _s.digital ? page_camera(p, c, st) : page_signal(p, c, st); break;
  }
  if (starting()) // (its page: nobody there yet to do it)
    _items.resize(static_cast<size_t>(_page));
  focus(p, before);
  if (_stepping && !_typing && !starting())
    hints(p, c.x, bottom + dp(3.5f));
  drop_list(p, static_cast<float>(w), static_cast<float>(h));
  if (starting())
    _hits.resize(rail_hits);
  return _preview;
}

void Menu::contours(Painter &p, float x0, float w, float h, Rect rail, Rect card) {
  constexpr Rgba kSand{205 / 255.f, 186 / 255.f, 168 / 255.f, 1};
  const auto hidden = [&](float x, float y) {
    for (const Rect &r : {rail, card})
      if (x > r.x + dp(11) && x < r.x + r.w - dp(11) && y > r.y + dp(4) && y < r.y + r.h - dp(4))
        return true;
    return x < -dp(20) || x > w + dp(20) || y < -dp(20) || y > h + dp(20);
  };
  for (size_t i = 0; i < std::size(kContours);) {
    const int kind = kContours[i], n = kContours[i + 1];
    Rgba c = kind == 2 ? skin::kOrange : kSand;
    c.a = kind == 2 ? 0.62f : kind == 1 ? 0.36f : 0.2f;
    const float wide = std::max(1.f, dp(kind == 0 ? 0.7f : 1.05f));
    const auto at = [&](int k) { return std::pair(x0 + dp(kContours[i + 2 + 2 * static_cast<size_t>(k)] / 4.f), dp(kContours[i + 3 + 2 * static_cast<size_t>(k)] / 4.f)); };
    auto [x, y] = at(0);
    for (int k = 1; k < n; k++) {
      const auto [u, v] = at(k);
      if (!hidden(x, y) || !hidden(u, v))
        p.line(x, y, u, v, wide, c);
      x = u, y = v;
    }
    i += 2 + 2 * static_cast<size_t>(n);
  }
}

void Menu::hints(Painter &p, float x, float y) {
  const float h = dp(17);
  const int px = sp(11), cap_px = sp(10);
  const bool sticks = _by == By::Sticks, pad = _by == By::Pad;
  const auto ground = [&](float from, float to) { p.rect(from, y - dp(2), to - from, h + dp(4), {0, 0, 0, 1}); }; // (over the lines behind the menu)
  const auto cap = [&](float w) {
    const float r = pad ? h / 2 : dp(4);
    ground(x - dp(5), x + w);
    p.rect(x, y, w, h, {38 / 255.f, 40 / 255.f, 44 / 255.f, 1}, r), p.outline(x, y, w, h, {1, 1, 1, 87 / 255.f}, r, std::max(1.f, dp(0.7f)));
  };
  const auto named = [&](const char *name) { // a key by its name
    const float w = std::max(h, p.width(name, cap_px) + dp(10));
    cap(w);
    p.text(x + (w - p.width(name, cap_px)) / 2, y + h / 2 + static_cast<float>(cap_px) * 0.36f, name, cap_px, skin::kText);
    x += w;
  };
  const auto arrow = [&](float mx, float my, int dx, int dy) { // (a small triangle that points there)
    const int n = std::max(3, static_cast<int>(std::lround(dp(3.4f))));
    for (int k = 0; k < n; k++) {
      const float a = static_cast<float>(k) - static_cast<float>(n) / 2, half = static_cast<float>(dx + dy > 0 ? n - k : k + 1);
      dy ? p.rect(std::round(mx) - half, std::round(my + a), 2 * half, 1, skin::kText) : p.rect(std::round(mx + a), std::round(my) - half, 1, 2 * half, skin::kText);
    }
  };
  const auto stick = [&](float u, float v) { // where the right stick goes
    const float d = dp(4.5f), room = h - d - dp(4);
    p.rect(x + dp(2) + (0.5f + u) * room, y + dp(2) + (0.5f + v) * room, d, d, skin::kOrange, d / 2);
  };
  const auto say = [&](const std::string &words) {
    const float from = x + dp(5.5f);
    ground(x, from + p.width(words, px) + dp(18));
    x = p.text(from, y + h / 2 + static_cast<float>(px) * 0.36f, words, px, skin::kText) + dp(18);
  };
  const auto sideways = [&](int dx, const char *button) { // Select's, Back's
    if (pad)
      return named(button);
    cap(h), sticks ? stick(0.5f * static_cast<float>(dx), 0) : arrow(x + h / 2, y + h / 2, dx, 0), x += h;
  };
  const bool tabs = _focus == kOnTabs;
  const Item *const it = _focus >= 0 && _focus < static_cast<int>(_items.size()) ? &_items[static_cast<size_t>(_focus)] : nullptr;
  const bool slides = _inside && it && it->n == 0, picks = _inside && !slides;
  const std::string select = slides ? "Done" : picks ? "Take it" : tabs ? "Go in" : _focus == kOnPreview ? "Close the menu" : it && !(it->hand && sticks) ? it->does : "";
  const std::string back = picks ? "Cancel" : slides ? "Done" : tabs ? "Close" : "To the tabs";
  cap(h);
  if (sticks)
    stick(0, 0.5f), stick(0, -0.5f);
  else
    arrow(x + h / 2, y + h * 0.29f, 0, -1), arrow(x + h / 2, y + h * 0.71f, 0, 1);
  x += h, say(slides ? "Change" : picks ? "Choose" : tabs ? "Change tab" : "Move");
  if (!select.empty() && select != back)
    sideways(1, "A"), say(select);
  sideways(-1, "B"), say(back);
  if (!sticks && !_inside && !tabs)
    named(pad ? "Start" : "Esc"), say("Close");
}

void Menu::over(Painter &p, const MenuState &st) {
  // the dot (its tone) and the headline over the preview's top left, on a shade so they read over any picture
  const MenuState::Tone tone = starting() ? MenuState::Tone::Searching : st.tone;
  const Rgba dot = tone == MenuState::Tone::Locked ? skin::kAccent : tone == MenuState::Tone::Searching ? skin::kWarn : skin::kText3;
  const float x = _preview.x + dp(11), y = _preview.y + dp(10);
  const std::string words = starting() ? "Starting" : tone == MenuState::Tone::Locked ? std::string() : st.headline;
  const float tw = words.empty() ? 0 : p.width(words, sp(12.5f)) + dp(7);
  p.rect(x - dp(5), y - dp(4), dp(8) + tw + dp(10), dp(16), {0, 0, 0, 0.45f}, dp(8));
  p.rect(x, y, dp(8), dp(8), dot, dp(4));
  if (!words.empty())
    p.text(x + dp(15), y + dp(8), words, sp(12.5f), skin::kText);
}

void Menu::scan_row(Painter &p, Rect c, float y, const MenuState &st, float until) {
  const int bpx = sp(14);
  const std::string label = "Update";
  const Rect b{c.x, y, p.width(label, bpx) + 2 * dp(18), dp(kScanRowDp)};
  p.rect(b.x, b.y, b.w, b.h, st.scanning || !st.can_scan ? skin::kFill : skin::kFillStrong, b.h / 2);
  p.outline(b.x, b.y, b.w, b.h, skin::kStroke, b.h / 2, std::max(1.f, dp(1)));
  p.text(b.x + dp(18), b.y + b.h / 2 + static_cast<float>(bpx) * 0.36f, label, bpx, st.scanning || !st.can_scan ? skin::kText3 : skin::kText);
  if (st.can_scan) {
    hit(b, b.h / 2, [this, busy = st.scanning] {
      if (!busy)
        _a.scan();
    });
    _items.back().does = st.scanning ? "" : "Update";
  }
  const std::string what = _s.digital ? "cameras" : "video"; // (it looks for)
  const std::string words = starting() ? "" : !st.can_scan                             ? _s.digital ? "Waits for the link" : "Needs an adapter on Video (Signal)"
                            : st.scanning && (st.scan_step < 1 || st.scan_steps < 1) ? "Scanning"
                            : st.scanning                            ? "Scanning " + std::to_string(st.scan_step) + " of " + std::to_string(st.scan_steps)
                            : st.scan_age < 0                        ? "Looks for " + what + " on every channel"
                            : st.found.empty() && st.cameras.empty() ? "No " + what + " found on any channel" + (_s.digital && st.scan_steps == static_cast<int>(std::size(kCameraChannels)) ? " (at 20 MHz: this adapter cannot do 10)" : "")
                            : st.scan_age < 1                        ? "Updated just now"
                                                                     : "Updated " + std::to_string(st.scan_age) + " min ago";
  if (b.x + b.w + dp(14) + p.width(words, sp(12.5f)) + dp(14) < until)
    p.text(b.x + b.w + dp(14), b.y + b.h / 2 + dp(4.5f), words, sp(12.5f), skin::kText2);
}

float Menu::says(Painter &p, Rect c, float y, const std::string &name, int at, int n, const std::string &words) {
  const float base = y + dp(kScanRowDp) / 2 + dp(4.5f), gap = dp(8.4f), unit = dp(2.9f), bars_w = n > 0 ? unit * 6.1f + gap : 0;
  const std::string mhz = std::to_string(at) + " MHz";
  const float from = c.x + c.w - p.width(name, sp(14.5f)) - gap - p.width(mhz, sp(12.5f)) - gap - bars_w - p.width(words, sp(12.5f));
  float x = p.text(from, base, name, sp(14.5f), skin::kText) + gap;
  x = p.text(x, base, mhz, sp(12.5f), skin::kText2) + gap;
  bars(p, x + bars_w - gap, base, unit, n, skin::kAccent, skin::kFillStrong);
  p.text(x + bars_w, base, words, sp(12.5f), skin::kText2);
  return from;
}

void Menu::see_first(Painter &p, Rect c, float y, const std::string &title) {
  const char *const words = "A scan takes a few seconds. The picture is away meanwhile";
  p.text(c.x + (c.w - p.width(title, sp(14.5f))) / 2, y, title, sp(14.5f), skin::kText);
  p.text(c.x + (c.w - p.width(words, sp(12.5f))) / 2, y + dp(19), words, sp(12.5f), skin::kText2);
}

void Menu::tags(Painter &p, Rect c, float top, float floor, float unit, const std::vector<Tag> &tags) {
  const float h = dp(21), step = dp(24.5f), pad = dp(7), play = dp(11);
  const int px = sp(13);
  struct Put {
    float x, y, half; // (y: its top)
  };
  std::vector<Put> put;
  for (const Tag &t : tags) { // the places first: the lines go under all of them
    const float bars_w = t.bars > 0 ? unit * 6.1f + dp(5) : 0, half = (p.width(t.name, px) + 2 * pad + (t.on ? play : 0) + bars_w) / 2;
    Put at{std::clamp(t.x, c.x + half, c.x + c.w - half), floor - h - dp(5), half};
    for (size_t k = 0; k < tags.size(); k++)
      for (const Put &q : put)
        if (std::abs(q.x - at.x) < q.half + half + dp(3) && std::abs(q.y - at.y) < step - 1)
          at.y = q.y - step;
    at.y = std::max(top, at.y);
    put.push_back(at);
    p.rect(t.x - dp(0.5f), at.y + h, std::max(1.f, dp(1)), floor - at.y - h, faded(skin::kText3, t.grown));
    if (t.act) // (its column too; a name over it goes first)
      _hits.push_back({{t.x - dp(9), floor, dp(18), dp(kChartRoomDp)}, [act = t.act](float, float) { act(); }});
  }
  for (size_t i = 0; i < tags.size(); i++) {
    const Tag &t = tags[i];
    const Rect r{put[i].x - put[i].half, put[i].y, 2 * put[i].half, h};
    p.rect(r.x, r.y, r.w, r.h, faded(t.on ? skin::kWhite : skin::kPanel, t.grown), h / 2);
    if (!t.on)
      p.outline(r.x, r.y, r.w, r.h, faded(skin::kText3, t.grown), h / 2, std::max(1.f, dp(1)));
    float x = r.x + pad;
    if (t.on) { // (a play mark: the one watched)
      const float n = std::round(dp(4)), mid = std::round(r.y + h / 2);
      for (float k = 0; k < 2 * n; k++)
        p.rect(std::round(x) + k, mid - n + k / 2, 1, 2 * n - k, skin::kOnLight);
      x += play;
    }
    p.text(x, r.y + h / 2 + static_cast<float>(px) * 0.36f, t.name, px, faded(t.on ? skin::kOnLight : skin::kText, t.grown));
    if (t.bars > 0)
      bars(p, r.x + r.w - pad, r.y + h / 2 + unit * 2.2f, unit, t.bars, faded(t.on ? kGoodOnLight : skin::kAccent, t.grown), faded(t.on ? kDimOnLight : skin::kFillStrong, t.grown));
    if (t.act) {
      hit(r, h / 2, t.act);
      _items.back().id = t.id, _items.back().does = t.does;
    }
  }
}

void Menu::link_rows(Painter &p, Rect c, float y, const std::vector<LinkRow> &rows, std::function<void(int id)> pick) {
  if (rows.empty())
    return;
  const float each = dp(kTileDp + kTileGapDp), room = c.y + c.h - y;
  size_t fit = rows.size();
  if (static_cast<float>(fit) * each - dp(kTileGapDp) > room) // (and a line that says how many more)
    fit = static_cast<size_t>(std::max(1.f, (room - dp(18)) / each)); // (one always: else none could be picked)
  const size_t from = std::min(_rows_from, rows.size() - fit), end = from + fit; // (the last ones: as many, so that "more" stays where it is)
  for (size_t i = from; i < end; i++) {
    const LinkRow &r = rows[i];
    const Rect t{c.x, y, c.w, dp(kTileDp)};
    p.rect(t.x, t.y, t.w, t.h, r.shown ? kChosen : skin::kFill, dp(14));
    if (!r.shown)
      p.outline(t.x, t.y, t.w, t.h, skin::kStroke, dp(14), std::max(1.f, dp(1)));
    const float mid = t.y + t.h / 2;
    p.text(t.x + dp(14), mid - dp(2), r.title, sp(15), r.shown ? skin::kOnLight : skin::kText);
    p.text(t.x + dp(14), mid + dp(16), r.detail, sp(11.5f), r.shown ? kOnChosen : skin::kText2);
    hit(t, dp(14), [pick, id = r.id] { pick(id); });
    _items.back().id = r.id;
    y += each;
  }
  if (fit < rows.size()) { // (a click: the next ones, and from the first again)
    const std::string more = std::to_string(rows.size() - (end - from)) + " more";
    p.text(c.x, y + dp(12.5f), more, sp(12.5f), skin::kText2);
    hit({c.x, y, c.w, dp(18)}, dp(6), [this, next = end < rows.size() ? end : 0] { _rows_from = next; });
    _items.back().id = 0x40000;
  }
}

float Menu::slider(Painter &p, Rect c, float y, const std::string &value, float t, float step, std::function<void(float t)> set) {
  const float rh = dp(58);
  p.text(c.x, y + rh / 2 + dp(5), value, sp(15), skin::kText);
  const Rect track{c.x + dp(90), y + rh / 2 - dp(2), c.w - dp(100), dp(4)};
  p.rect(track.x, track.y, track.w, track.h, skin::kFillStrong, dp(2));
  p.rect(track.x, track.y, track.w * t, track.h, skin::kBurnt, dp(2));
  p.rect(track.x + track.w * t - dp(10), track.y + dp(2) - dp(10), dp(20), dp(20), {1, 1, 1, 1}, dp(10));
  const auto at = [track, set](float x) { set(std::clamp((x - track.x) / track.w, 0.f, 1.f)); };
  _hits.push_back({{track.x - dp(12), y, track.w + dp(24), rh}, [this, at](float x, float) {
                     at(x);
                     _dragging = at;
                   }});
  _items.push_back({{track.x - dp(12), y + rh / 2 - dp(14), track.w + dp(24), dp(28)}, dp(14), 0, 0, [=](int n) { set(std::clamp(t + static_cast<float>(n) * step, 0.f, 1.f)); }});
  _items.back().does = "Change";
  return rh;
}

float Menu::text_row(Painter &p, Rect c, float y, const std::string &title, const std::string &detail, std::string &text, const char *hint,
                     std::function<void()> forget) {
  const float fw = std::min(dp(330), c.w * 0.5f), bw = dp(84), gap = dp(8);
  const float right = forget ? bw + gap : 0;
  const float h = setting_row(p, c, y, title, detail, fw + right);
  const Rect f{c.x + c.w - fw - right, y + (h - dp(kRowDp)) / 2, fw, dp(kRowDp)};
  const bool typing = _typing == &text;
  p.rect(f.x, f.y, f.w, f.h, skin::kFill, dp(10));
  p.outline(f.x, f.y, f.w, f.h, typing ? Rgba{1, 1, 1, 0.85f} : skin::kStroke, dp(10), std::max(1.f, dp(typing ? 1.5f : 1)));
  const int px = sp(13.5f);
  const float base = f.y + f.h / 2 + dp(5);
  std::string shown = text; // (its end, where it is longer than the field)
  while (!shown.empty() && p.width(shown, px) > f.w - dp(28))
    shown.erase(0, 1);
  const float tx = f.x + dp(12);
  if (shown.empty() && !typing)
    p.text(tx, base, hint, px, skin::kText2);
  const float end = p.text(tx, base, shown, px, skin::kText); // (where it ends)
  if (typing)
    p.rect(end + dp(1), f.y + dp(9), std::max(1.f, dp(1.5f)), f.h - dp(18), skin::kText, 0);
  hit(f, dp(10), [this, &text] { _typing = &text; });
  _items.back().hand = true, _items.back().id = 0x20000; // (a page has one; it moves when it can be forgotten)
  if (forget) {
    const Rect fb{f.x + f.w + gap, f.y, bw, f.h};
    p.rect(fb.x, fb.y, fb.w, fb.h, skin::kFill, fb.h / 2);
    p.text(fb.x + (fb.w - p.width("Forget", sp(13))) / 2, fb.y + fb.h / 2 + dp(4.5f), "Forget", sp(13), skin::kText);
    hit(fb, fb.h / 2, forget);
    _items.back().hand = true;
  }
  return h;
}

// ---- the two Channel pages: the same rows in the same places, drawn by these

void Menu::heading(Painter &p, Rect c, const std::string &title, const std::string &note, float w) {
  p.text(c.x, c.y + dp(14), title, sp(15), skin::kText);
  if (!note.empty())
    p.text(c.x, c.y + dp(33.5f), p.wrap(note, sp(12.5f), w).front(), sp(12.5f), skin::kText2);
}

void Menu::tile(Painter &p, Rect t, bool chosen, bool pointed, bool there) {
  if (chosen)
    return p.rect(t.x, t.y, t.w, t.h, kChosen, dp(14));
  if (pointed || there)
    p.rect(t.x, t.y, t.w, t.h, skin::kFillStrong, dp(14));
  p.outline(t.x, t.y, t.w, t.h, pointed ? skin::kText2 : skin::kStroke, dp(14), std::max(1.f, dp(pointed ? 1.5f : 1)));
}

void Menu::column(Painter &p, float x, float half, float base, int n, Rgba lit, float grown) {
  for (int k = 0; k < kCells; k++) {
    const Rect b{x - half, base - static_cast<float>(k + 1) * dp(kCellDp) + dp(1), 2 * half, dp(kCellDp - 4)};
    const float up = k < n ? std::clamp(grown * static_cast<float>(n - k), 0.f, 1.f) : 0; // (the upper ones last)
    if (up < 1)
      p.outline(b.x, b.y, b.w, b.h, {1, 1, 1, 43 / 255.f}, dp(2), std::max(1.f, dp(0.7f)));
    if (up > 0)
      p.rect(b.x, b.y, b.w, b.h, faded(lit, up), dp(2));
  }
}

void Menu::under(Painter &p, float x, float base, const std::string &name, int px, bool lit, bool watched) {
  p.text(x - p.width(name, px) / 2, base + dp(17), name, px, lit ? skin::kText : skin::kText3);
  if (!watched)
    return p.rect(x - dp(0.5f), base + dp(2.5f), std::max(1.f, dp(1)), dp(3.5f), skin::kText3);
  for (float n = std::round(dp(3.5f)), k = 0; k < n; k++)
    p.rect(x - k, base + dp(1.5f) + k, 2 * k + 1, 1, skin::kText);
}

float Menu::grown(int id) {
  auto near = _born.lower_bound(id - 3); // (a second look at a transmitter can move it by a little)
  if (near == _born.end() || near->first > id + 3)
    near = _born.emplace(id, _light.at >= 0 && _light.lit(_now) > 0 ? _now : 0).first; // (what was there before the light was: at once)
  const float t = std::min(1.f, static_cast<float>((_now - near->second) / 0.32));
  _moving |= t < 1;
  return t;
}

void Menu::light(Painter &p, Rect c, float x, float half, float y, float h) {
  const float part = _light.lit(_now);
  if (part <= 0)
    return;
  _moving = true;
  if (_light.on) // after it, the faster the further off: steps come unevenly, and are told of 10 times a second
    _light.at = x < _light.at || _light.at < 0 ? x - half : _light.at + (x - _light.at) * (1 - std::exp(static_cast<float>(_light.drawn - _now) / 0.25f)); // (lower: the low band's turn)
  _light.drawn = _now;
  const float at = _light.at, w = half * 1.5f;
  for (int i = 0; i < 3; i++) { // its trail
    const float from = std::max(c.x, at - static_cast<float>(i + 1) * w), to = std::min(c.x + c.w, at - static_cast<float>(i) * w);
    if (to > from)
      p.rect(from, y, to - from, h, faded(skin::kOrange, part * std::array{0.3f, 0.17f, 0.08f}[static_cast<size_t>(i)]));
  }
  p.rect(std::clamp(at, c.x, c.x + c.w) - dp(1), y - dp(3), dp(2), h + dp(3), faded(skin::kOrange, part), dp(1));
}

void Menu::page_channel(Painter &p, Rect c, const MenuState &st) {
  // the channel watched, and the bands' letters at the row's right end
  const std::vector<Band> &bs = bands();
  std::vector<std::string> letters;
  int sel = 0;
  for (size_t i = 0; i < bs.size(); i++) {
    letters.push_back(std::string(1, bs[i].letter));
    if (bs[i].letter == _s.band)
      sel = static_cast<int>(i);
  }
  const float seg_w = std::min(c.w * 0.62f, dp(56) * static_cast<float>(letters.size()));
  const Rect picker{c.x + c.w - seg_w, c.y, seg_w, dp(kRowDp)};
  segmented(p, picker, letters, sel, [this, &bs](int i) {
    _s.band = bs[i].letter;
    _s.save();
  });
  _items.back().does = "Change band";
  // What a scan found: on its channel's button, and in the chart under them, as it finds it
  const std::vector<Found> &found = st.found;
  const auto on_it = [](double a, double b) { return std::abs(a - b) < 4; };
  const auto id_of = [](const Found &f) { return static_cast<int>(std::lround(f.mhz)); };
  const auto at = [&](double mhz) { // (the strongest there)
    const Found *best = nullptr;
    for (const Found &f : found)
      if (on_it(f.mhz, mhz) && (!best || f.snr_db > best->snr_db))
        best = &f;
    return best;
  };
  constexpr double kLow = 5635, kHalf = 16; // (a scan goes up from here, then through what is under it; so much it sees on either side)
  const auto looked = [&](double mhz) { // has the scan been there, and gone on?
    return st.scanning ? st.scan_mhz > 0 && (st.scan_mhz > kLow ? mhz > kLow && mhz < st.scan_mhz - kHalf : mhz > kLow || mhz < st.scan_mhz - kHalf) : st.scan_age >= 0;
  };
  const auto watch = [this](double mhz) { return [this, mhz] { _s.watch(mhz), _a.tune(); }; };
  const auto name_of = [&](double mhz) {
    const Channel *ch = channel_at(static_cast<int>(std::lround(mhz)), _s.band);
    return ch ? ch->name() : std::to_string(static_cast<int>(std::lround(mhz)));
  };
  heading(p, c, _s.channel_mhz > 0 ? (channel_at(_s.channel_mhz, _s.band) ? name_of(_s.channel_mhz) + " \xc2\xb7 " : "") + std::to_string(_s.channel_mhz) + " MHz" : "No channel picked",
          std::string(bs[static_cast<size_t>(sel)].name) + ": press one to watch", picker.x - c.x - dp(10));
  // the eight channels, two rows of four: name, frequency, and bars where the scan found video on it
  const std::vector<Channel> chs = channels_of(_s.band);
  const double marked = _marked >= kTileId && _marked < kTileId + static_cast<int>(chs.size()) ? chs[static_cast<size_t>(_marked - kTileId)].mhz : _marked > 0 && _marked < kTileId ? _marked : 0;
  const float tile_w = (c.w - 3 * dp(kTileGapDp)) / 4;
  for (size_t i = 0; i < chs.size(); i++) {
    const Rect t{c.x + static_cast<float>(i % 4) * (tile_w + dp(kTileGapDp)), c.y + dp(kTilesAtDp) + static_cast<float>(i / 4) * dp(64 + kTileGapDp), tile_w, dp(64)};
    const bool chosen = chs[i].mhz == _s.channel_mhz;
    const Found *const f = at(chs[i].mhz);
    tile(p, t, chosen, on_it(marked, chs[i].mhz) && (_marked < kTileId || !_stepping), f); // (the steps on the button itself: their ring)
    const float mid = t.y + t.h / 2;
    p.text(t.x + dp(14), mid + dp(1), chs[i].name(), sp(19), chosen ? skin::kOnLight : skin::kText);
    p.text(t.x + dp(14), mid + dp(17), std::to_string(chs[i].mhz), sp(11.5f), chosen ? kOnChosen : skin::kText2);
    if (f)
      bars(p, t.x + t.w - dp(13), mid + dp(8), dp(3.2f), bars_for(f->snr_db), faded(chosen ? kGoodOnLight : skin::kAccent, grown(id_of(*f))), chosen ? kDimOnLight : skin::kFillStrong);
    hit(t, dp(14), watch(chs[i].mhz));
    _items.back().id = kTileId + static_cast<int>(i);
    _items.back().does = chosen ? "" : "Watch " + chs[i].name();
    if (chosen)
      _start = static_cast<int>(_items.size()) - 1;
  }
  // Update, and what the scan is doing
  const float sy = c.y + dp(kScanAtDp);
  float until = c.x + c.w;
  if (marked > 0) {
    const Found *f = at(marked);
    until = says(p, c, sy, name_of(marked), static_cast<int>(std::lround(marked)), f ? bars_for(f->snr_db) : 0,
         on_it(marked, _s.channel_mhz) ? "Watching" : f ? "Video" : looked(marked) ? "No video" : "Not scanned");
  }
  scan_row(p, c, sy, st, until);
  // The chart: the band from its lowest channel to its highest, a column of four blocks on each channel of the band chosen and on
  // each transmitter found, filled as its bars are
  constexpr double kFrom = 5350, kTo = 5970;
  const auto x_of = [&](double mhz) { return c.x + static_cast<float>((mhz - kFrom) / (kTo - kFrom)) * c.w; };
  const float top = sy + dp(kScanRowDp) + dp(4), base = c.y + c.h - dp(kBaseDp), half = dp(7.7f), roof = base - dp(kCells * kCellDp);
  const bool chart = base - top >= dp(kChartRoomDp);
  if (chart) {
    const Rgba faint{1, 1, 1, 77 / 255.f};
    if (marked > 0 && (looked(marked) || at(marked)))
      p.rect(x_of(marked) - dp(12), roof - dp(4), dp(24), base - roof + dp(9), {1, 1, 1, 31 / 255.f}, dp(7));
    light(p, c, x_of(st.scan_mhz > 0 ? st.scan_mhz : kLow), x_of(kHalf) - x_of(0), roof - dp(4), base - roof + dp(4));
    for (double m = kFrom + 4; m < kTo; m += 4)
      looked(m) ? p.rect(x_of(m) - dp(2), base, dp(4), std::max(1.f, dp(0.7f)), faint) : p.rect(x_of(m) - dp(0.8f), base - dp(1), dp(1.7f), dp(1.7f), faint, dp(0.8f));
    for (const Channel &ch : chs)
      if (looked(ch.mhz) && std::none_of(found.begin(), found.end(), [&](const Found &f) { return std::abs(x_of(f.mhz) - x_of(ch.mhz)) < 2 * half; }))
        column(p, x_of(ch.mhz), half, base, 0, {}, 1);
    for (const Found &f : found)
      column(p, x_of(f.mhz), half, base, bars_for(f.snr_db), skin::kAccent, grown(id_of(f)));
    // under it the band's channels, the one watched pointed at, and the frequencies
    for (const Channel &ch : chs)
      under(p, x_of(ch.mhz), base, ch.name(), sp(11), ch.mhz == _s.channel_mhz || on_it(marked, ch.mhz), ch.mhz == _s.channel_mhz);
    if (_s.channel_mhz > 0 && std::none_of(chs.begin(), chs.end(), [&](const Channel &ch) { return ch.mhz == _s.channel_mhz; }))
      under(p, x_of(_s.channel_mhz), base, "", sp(11), true, true); // (another band's)
    for (int m = 5400; m < static_cast<int>(kTo); m += 100) {
      const std::string words = std::to_string(m) + (m == 5400 ? " MHz" : "");
      p.text(x_of(m) - p.width(words, sp(10)) / 2, base + dp(29), words, sp(10), skin::kText3);
    }
    if (!st.scanning && st.scan_age < 0 && found.empty())
      see_first(p, c, roof + dp(1.5f * kCellDp), "See who is on the air");
  }
  // the names: what was found (a click watches it), and the channel watched
  std::vector<Tag> names;
  bool watched = false;
  for (const Found &f : found) {
    const bool on = _s.channel_mhz > 0 && on_it(f.mhz, _s.channel_mhz);
    watched |= on;
    names.push_back({x_of(f.mhz), name_of(f.mhz), bars_for(f.snr_db), on, id_of(f), watch(f.mhz), on ? "" : "Watch " + name_of(f.mhz), on ? 1 : grown(id_of(f))});
  }
  if (!watched && _s.channel_mhz > 0 && chart)
    names.push_back({x_of(_s.channel_mhz), name_of(_s.channel_mhz), 0, true, -1, {}, ""});
  std::stable_sort(names.begin(), names.end(), [](const Tag &a, const Tag &b) { return a.x < b.x; });
  tags(p, c, top, roof - dp(1), dp(2.6f), names);
}

void Menu::page_link(Painter &p, Rect c, const MenuState &st) {
  float y = c.y + switch_row(p, c, c.y, "Retransmission", "On: transmits, and lost video is sent again. One such viewer per camera\nOn the ground: changes here, except power, can stop the picture for about 10 s", _s.retransmit, [this](bool on) {
    _s.retransmit = on;
    _s.save();
    _a.link();
  });
  if (_s.retransmit) { // what it transmits with: from 31 dB under the adapter's own power up to that
    y += setting_row(p, c, y, "Adapter power", "In dB under full power", 0);
    constexpr float kLow = 31;
    const float db = std::min(kLow, static_cast<float>(-_s.tx_qdb) / 4);
    y += slider(p, c, y, _s.tx_qdb == 0 ? "Full" : "-" + std::to_string(static_cast<int>(db)) + " dB", 1 - db / kLow, 1 / kLow, [this](float t) {
      const int q = -4 * static_cast<int>(std::lround((1 - t) * kLow)); // (whole dB)
      if (q != _s.tx_qdb) {
        _s.tx_qdb = q;
        _a.link();
      }
    });
  }
  if (!st.tx_ports.empty()) { // which one transmits
    divider(p, c, y);
    const bool one = st.tx_ports.size() == 1;
    const float w = one ? p.width(st.tx_names[0], sp(13.5f)) : dp(200), h = setting_row(p, c, y, "TX adapter", st.tx_note, w);
    if (one)
      p.text(c.x + c.w - w, y + h / 2 + dp(4.5f), st.tx_names[0], sp(13.5f), skin::kText2);
    else
      dropdown(p, {c.x + c.w - w, y + (h - dp(kRowDp)) / 2, w, dp(kRowDp)}, st.tx_names,
                static_cast<int>(std::find(st.tx_ports.begin(), st.tx_ports.end(), st.tx_port) - st.tx_ports.begin()), [this, ports = st.tx_ports, on = st.tx_port](int i) {
        if (ports[static_cast<size_t>(i)] == on && (_s.tx_port == on || _s.tx_port.empty())) // (else: it took over from the one chosen)
          return;
        _s.tx_port = ports[static_cast<size_t>(i)];
        _s.save();
        _a.transmitter();
      });
    y += h;
  }
  y = adapter_rows(p, c, y, st);
}

void Menu::page_camera(Painter &p, Rect c, const MenuState &st) {
  constexpr float kClose = 7; // (six rows, and words under them)
  float y = c.y;
  const auto key_row = [&] {
    y += text_row(p, c, y, "Camera key", st.key_note, _key, st.has_key ? "saved" : "none", st.has_key ? [this] { _a.key(""); } : std::function<void()>());
  };
  if (!st.commands && (_was.camera.empty() || _was.camera != st.camera_name)) { // (it has not said them yet)
    y += setting_row(p, c, y, "Camera settings", st.locked_note, 0);
    divider(p, c, y);
    key_row();
    return;
  }
  size_t hits = _hits.size(), items = _items.size();
  const auto dim = [&](bool off, Rect r) { // what was drawn since the last time, in r: there, but not to be had
    if (off) {
      p.rect(r.x - dp(2), r.y, r.w + dp(4), r.h, faded(skin::kPanel, 0.6f));
      _hits.erase(_hits.begin() + static_cast<std::ptrdiff_t>(hits), _hits.end());
      for (; items < _items.size(); items++) // (they stay for the steps, so that the mark does)
        _items[items].n = 1, _items[items].pick = [](int) {}, _items[items].does.clear();
    }
    hits = _hits.size(), items = _items.size();
  };
  { // one choice in two rows, by the channel's width: one button of both is lit
    static const std::vector<std::string> wide{"auto", "auto60", "4000", "8000", "12000"}, narrow{"1500"};
    const std::string words = std::string("Auto, or fixed Mbit/s. ") + (_was.has_10 ? "10 MHz reaches further, at 30 fps" : "This adapter cannot do 10 MHz") + ". On the ground: a change can stop the picture for 10 s";
    const float each = dp(60), w = each * static_cast<float>(wide.size()), x = c.x + c.w - w, label = dp(56), row = dp(kRowDp), gap = dp(6);
    const float h = std::max(setting_row(p, c, y, "Link mode", st.range_note.empty() ? words : st.range_note, w + label, kClose), 2 * row + gap + 2 * dp(kClose)), top = y + (h - 2 * row - gap) / 2;
    const auto modes = [&](float at, const char *mhz, const std::vector<std::string> &labels, const std::vector<std::string> &values) {
      p.text(x - label, at + row / 2 + dp(4.5f), mhz, sp(12.5f), skin::kText2);
      segmented(p, {x, at, each * static_cast<float>(values.size()), row}, labels, static_cast<int>(std::find(values.begin(), values.end(), _was.quality) - values.begin()), [this, &values](int i) {
        if (values[static_cast<size_t>(i)] != _was.quality)
          _a.quality(values[static_cast<size_t>(i)]);
      });
    };
    modes(top, "20 MHz", {"Auto 50", "Auto 60", "4", "8", "12"}, wide);
    dim(!st.commands, {c.x, y, c.w, h});
    modes(top + row + gap, "10 MHz", {"1.5"}, narrow);
    dim(!st.commands || !_was.has_10, {x - label, top + row + gap, w + label, row});
    y += h;
  }
  divider(p, c, y);
  const auto says = [&](const char *k) {
    const auto i = _was.settings.find(k);
    return i != _was.settings.end() ? i->second : std::string();
  };
  const auto choose = [&](const char *name, const std::string &value, const std::string &title, const std::string &detail, const std::vector<std::string> &labels, const std::vector<std::string> &to, float seg) {
    y += choice_row(p, c, y, title, detail, dp(seg), labels, static_cast<int>(std::find(to.begin(), to.end(), value) - to.begin()),
                    [this, name, to](int i) { _a.setting(name, to[static_cast<size_t>(i)]); }, kClose);
    divider(p, c, y);
  };
  const auto on_off = [&](const char *name, const std::string &title, const std::string &detail) {
    const bool known = !says(name).empty();
    y += switch_row(p, c, y, title, known ? detail : "The camera does not say just now", says(name) == "1", [this, name, known](bool on) {
      if (known)
        _a.setting(name, on ? "1" : "0");
    }, kClose);
    divider(p, c, y);
  };
  if (const float from = y; !_was.settings.empty()) { // (a value it leaves out for a moment: its row stays, so none moves under a finger)
    const std::string q = says("txpwr_qdb"); // in quarter dB under the camera's own full power
    // (down to where the signal still follows: measured on a camera with a 0bda:f72b, below about -13 dB it hardly falls)
    std::vector<std::string> labels{"-12", "-6", "-3", "Full"}, to{"-48", "-24", "-12", "0"};
    const bool automatic = says("txpwr_auto") == "1" && says("trial").empty(); // (it stays on under a power on trial)
    char now[24] = "";
    if (!q.empty() && (automatic || std::find(to.begin(), to.end(), q) == to.end())) // (or set elsewhere)
      std::snprintf(now, sizeof now, ", now %.4g", std::atoi(q.c_str()) / 4.0);
    if (!says("txpwr_auto").empty()) // (else the camera is older than it)
      labels.insert(labels.begin(), "Auto"), to.insert(to.begin(), "auto");
    choose("txpwr_qdb", automatic ? "auto" : q, "Camera power", std::string("In dB under full power") + now + ". Set too low, it cannot be raised once the link is lost", labels, to, 48);
    static const std::vector<std::string> fec{"auto", "on", "off"};
    choose("fec", says("fec"), "Error correction", "Repairs lost video. On and Off last until the video restarts", {"Auto", "On", "Off"}, fec, 60);
    if (says("card") == "0") {
      y += setting_row(p, c, y, "Record on camera", "The camera has no memory card", 0, kClose);
      divider(p, c, y);
    } else {
      on_off("rec", "Record on camera", "On its memory card");
    }
    on_off("rec_boot", "Record from power-on", "The camera starts recording by itself");
    dim(!st.commands || st.settings.empty(), {c.x, from, c.w, y - from}); // (it says them again a moment after a change)
  }
  key_row();
  if (const std::string words = !st.commands ? st.locked_note : !st.setting_note.empty() || !st.settings.empty() ? st.setting_note : !_was.settings.empty() ? "The camera does not say its other settings just now" : "Camera power, error correction and recording need waybeam-now's wbn_set on the camera"; !words.empty())
    for (const std::string &l : p.wrap(words, sp(12.5f), c.w))
      p.text(c.x, y += dp(19), l, sp(12.5f), skin::kText2);
}

void Menu::page_camera_channel(Painter &p, Rect c, const MenuState &st) {
  heading(p, c, !st.camera.empty() ? st.camera : starting() ? "" : "No camera picked", st.move_note, c.w);
  { // how it is heard
    const float w = p.width(st.camera_note, sp(12.5f)), x = c.x + c.w - w;
    p.text(x, c.y + dp(14), st.camera_note, sp(12.5f), skin::kText2);
    bars(p, x - dp(8), c.y + dp(14), dp(2.9f), st.camera_bars, skin::kAccent, skin::kFillStrong);
  }
  constexpr int kAcross = 9;
  constexpr auto kChannels = static_cast<int>(std::size(kCameraChannels));
  // the cameras: the one chosen (id 0) on its channel, the others where the scan heard them
  std::vector<LinkRow> cameras;
  std::copy_if(st.cameras.begin(), st.cameras.end(), std::back_inserter(cameras), [](const LinkRow &r) { return !r.shown; });
  // The one chosen was heard on its channel, but at the other width: only one of the two is right, the one heard now or else the scan's
  const auto other = std::find_if(cameras.begin(), cameras.end(), [&](const LinkRow &r) { return r.id == _s.camera_id && r.channel == st.camera_channel; });
  const bool elsewhere = other != cameras.end() && st.camera_bars == 0;
  if (other != cameras.end() && !elsewhere)
    cameras.erase(other);
  if (st.camera_channel > 0 && !elsewhere)
    cameras.insert(cameras.begin(), {0, st.camera_name, "", true, st.camera_channel, st.camera_bars, st.camera_width});
  const auto mine = [&](int i) { return kCameraChannels[i] == st.camera_channel && !elsewhere; };
  const auto there = [&](int i) { // on its button: the one chosen, else the strongest
    LinkRow best{};
    for (const LinkRow &r : cameras)
      if (r.channel == kCameraChannels[i] && !best.shown && (r.shown || r.bars > best.bars)) // (1 at least)
        best = r;
    return best;
  };
  const auto risen = [&](const LinkRow &r) { return r.shown ? 1 : grown(kTileId + 4 * r.id); };
  const auto busy = [&](int i) { return static_cast<size_t>(i) < st.busy.size() ? st.busy[static_cast<size_t>(i)] : -1; };
  const auto level = [](int percent) { return percent < 10 ? 0 : percent < 25 ? 1 : percent < 50 ? 2 : percent < 75 ? 3 : 4; };
  int marked = _marked >= kTileId && _marked < kTileId + kChannels ? _marked - kTileId : -1;
  LinkRow named = marked >= 0 ? there(marked) : LinkRow{}; // (the camera marked, by its button or its name in the chart)
  for (const LinkRow &r : cameras)
    if (r.id > 0 && r.id == _marked)
      named = r, marked = static_cast<int>(std::find(std::begin(kCameraChannels), std::end(kCameraChannels), r.channel) - std::begin(kCameraChannels));
  if (marked >= kChannels)
    marked = -1;
  const bool can = st.commands && st.scan_age >= 0; // (move it: once a scan has ended; a channel nobody has looked at looks like a free one)
  const float gap = dp(kTileGapDp), w = (c.w - (kAcross - 1) * gap) / kAcross, ch_h = dp(40);
  for (int i = 0; i < kChannels; i++) {
    const int ch = kCameraChannels[i];
    const Rect t{c.x + static_cast<float>(i % kAcross) * (w + gap), c.y + dp(kTilesAtDp) + static_cast<float>(i / kAcross) * (ch_h + gap), w, ch_h};
    const bool on = mine(i);
    const LinkRow it = there(i);
    const std::string words = std::to_string(ch);
    tile(p, t, on, i == marked && (_marked < kTileId || !_stepping), !it.title.empty());
    if (it.title.empty()) {
      p.text(t.x + (t.w - p.width(words, sp(14))) / 2, t.y + t.h / 2 + dp(5), words, sp(14), on ? skin::kOnLight : can ? skin::kText : skin::kText3);
    } else {
      p.text(t.x + dp(8), t.y + dp(18), words, sp(14), on ? skin::kOnLight : skin::kText);
      p.text(t.x + dp(8), t.y + dp(32), it.title, sp(10), faded(on ? kOnChosen : skin::kText2, risen(it)));
      if (it.width == 10) { // (short in a narrow window; in full beside Update)
        const float left = t.w - dp(8) - p.width(it.title, sp(10)) - dp(4) - dp(7);
        const std::string mark = p.width("10 MHz", sp(10)) <= left ? "10 MHz" : "10";
        p.text(t.x + t.w - dp(7) - p.width(mark, sp(10)), t.y + dp(32), mark, sp(10), faded(on ? kOnChosen : skin::kText2, risen(it)));
      }
      const float room = t.w - dp(8) - p.width(words, sp(14)) - dp(4) - dp(7); // (little, in a narrow window)
      bars(p, t.x + t.w - dp(7), t.y + dp(18), std::min(dp(2.5f), room / 6.1f), it.bars, faded(on ? kGoodOnLight : skin::kAccent, risen(it)), on ? kDimOnLight : skin::kFillStrong);
    }
    hit(t, dp(14), [this, ch, on, id = it.id, can] {
      if (id > 0)
        _a.camera(id);
      else if (!on && can)
        _a.move(ch);
    });
    _items.back().id = kTileId + i;
    _items.back().does = on ? "" : it.id > 0 ? "Watch " + it.title : can ? "Move camera to " + words : "";
    if (ch == st.camera_channel)
      _start = static_cast<int>(_items.size()) - 1;
  }
  const float y = c.y + dp(kScanAtDp);
  if (st.camera_channel == 0)
    _start = static_cast<int>(_items.size()); // (none picked: in at Update)
  float until = c.x + c.w;
  if (marked >= 0) {
    const int b = busy(marked);
    until = says(p, c, y, std::to_string(kCameraChannels[marked]), 5000 + 5 * kCameraChannels[marked], 0,
         (named.title.empty() ? "" : "Camera " + named.title + (named.width == 10 ? ", 10 MHz" : "") + (!named.shown ? named.detail : named.bars > 0 ? ", watching" : ", not heard") + " \xc2\xb7 ") +
             (b < 0 ? st.scan_age >= 0 ? "No reading" : "Not scanned" : std::array{"Quiet", "A little busy", "Busy", "Very busy", "Full"}[static_cast<size_t>(level(b))]) +
             (named.title.empty() && can ? " \xc2\xb7 moves your camera here" : ""));
  }
  scan_row(p, c, y, st, until);
  // The chart: a column on each channel, how busy it was
  const float top = y + dp(kScanRowDp) + dp(4), base = c.y + c.h - dp(kBaseDp), roof = base - dp(kCells * kCellDp), group = dp(11), cw = (c.w - 2 * group) / kChannels;
  if (base - top < dp(kChartRoomDp))
    return;
  const auto x_of = [&](int i) { return c.x + (static_cast<float>(i) + 0.5f) * cw + group * static_cast<float>(kCameraChannels[i] < 100 ? 0 : kCameraChannels[i] < 149 ? 1 : 2); };
  if (marked >= 0 && busy(marked) >= 0)
    p.rect(x_of(marked) - cw / 2 + dp(0.7f), roof - dp(6), cw - dp(1.4f), base - roof + dp(26), {1, 1, 1, 33 / 255.f}, dp(6));
  light(p, c, x_of(std::max(st.scan_step - 1, 0) % kChannels), cw / 2 - dp(0.7f), roof - dp(6), base - roof + dp(6));
  const bool again = st.scan_step > kChannels; // (the second time, for cameras at 10 MHz: the columns stay)
  for (int i = 0; i < kChannels; i++) {
    if (const int b = busy(i); b < 0 || (_light.on && !again && x_of(i) > _light.at)) // (not looked at yet, the light not past it, or the adapter cannot tell)
      p.rect(x_of(i) - dp(0.8f), base - dp(4), dp(1.7f), dp(1.7f), skin::kText3, dp(0.8f));
    else
      column(p, x_of(i), std::min(dp(7.7f), cw / 2 - dp(3)), base, level(b), {1, 1, 1, 140 / 255.f}, grown(5000 + 5 * kCameraChannels[i]));
    under(p, x_of(i), base, std::to_string(kCameraChannels[i]), sp(10), mine(i) || i == marked, mine(i));
  }
  const bool tells = st.scan_age < 0 || std::any_of(st.busy.begin(), st.busy.end(), [](int b) { return b >= 0; }); // (a MediaTek card does not)
  p.text(c.x, base + dp(29), tells ? "Blocks: how busy the channel is. Green: how strong the camera is" : "Green: how strong the camera is. This adapter does not measure how busy a channel is", sp(10), skin::kText3);
  std::vector<Tag> names; // (each camera its own, also of two on one channel: a click watches it)
  for (int i = 0; i < kChannels; i++)
    for (const LinkRow &r : cameras)
      if (r.channel == kCameraChannels[i])
        names.push_back({x_of(i), r.title, r.bars, r.shown, r.id, r.shown ? std::function<void()>() : [this, id = r.id] { _a.camera(id); }, "Watch " + r.title, risen(r)});
  tags(p, c, top, roof - dp(3), dp(2.6f), names);
  if (st.busy.empty() && !st.scanning)
    see_first(p, c, roof + dp(1.5f * kCellDp), "Find cameras and free channels");
}

void Menu::page_view(Painter &p, Rect c, const MenuState &st) {
  float y = c.y;
  if (_s.mode() == 0) { // (digital video says its own shape, so does a game)
    y += choice_row(p, c, y, "Aspect ratio", "The camera's shape", dp(56), {"4:3", "16:9"}, _s.wide ? 1 : 0, [this](int i) { _s.wide = i == 1, _s.save(); });
    divider(p, c, y);
  }
  y += choice_row(p, c, y, "Figures", "The signal's and video's, on the full-screen picture", dp(80), {"None", "Minimal", "Full"}, static_cast<int>(_s.info), [this](int i) { _s.info = static_cast<Info>(i), _s.save(); });
  divider(p, c, y);
  y += choice_row(p, c, y, "Figure style", "White characters, or two panels in the bottom corners", dp(100), {"Characters", "HUD"}, _s.hud ? 1 : 0, [this](int i) { _s.hud = i == 1, _s.save(); });
  divider(p, c, y);
  if (_s.hud) {
    y += switch_row(p, c, y, "HUD moves", "Its panels lean with your sticks. Needs an ELRS link", _s.hud_moves, [this](bool on) { _s.hud_moves = on, _s.save(); });
    divider(p, c, y);
  }
  if (!_s.simulator) { // (a game's is not there yet)
    y += switch_row(p, c, y, "Sound", !st.sound ? "No sound coming in" : _s.digital ? "From the camera's microphone" : "From the video transmitter", _s.sound, [this](bool on) { _s.sound = on, _s.save(), _a.sound(); });
    divider(p, c, y);
    y += switch_row(p, c, y, "Record on arm", st.arm_heard ? "REC when your quad arms, until 3 s after it disarms" : _s.uart || _s.elrs_link >= 0 ? "REC while your quad is armed. Now its arm switch is not heard" : "REC while your quad is armed. First pick your link (ELRS)", _s.rec_on_arm, [this](bool on) { _s.rec_on_arm = on, _s.save(); });
    divider(p, c, y);
  }
  if (!screen || !screen->any()) {
    switch_row(p, c, y, "Full screen", "Also F, F11 or a double click", fullscreen, [this](bool) { _a.fullscreen(); });
    return;
  }
  const float w = dp(200), h = setting_row(p, c, y, "Screen", screen->words(_now), w);
  const Rect at{c.x + c.w - w, y + (h - dp(kRowDp)) / 2, w, dp(kRowDp)};
  std::vector<std::string> names;
  for (const ScreenMode &m : screen->list())
    names.push_back(m.name());
  if (screen->trial()) { // (a button in the list's place: what was picked is kept with the same key pressed again)
    p.rect(at.x, at.y, at.w, at.h, skin::kWhite, at.h / 2);
    const std::string keep = "Keep";
    p.text(at.x + (at.w - p.width(keep, sp(13.5f))) / 2, at.y + at.h / 2 + dp(4.5f), keep, sp(13.5f), skin::kOnLight);
    hit(at, at.h / 2, [this] { screen->keep(); });
    _items.back().does = "Keep";
  } else {
    dropdown(p, at, names, screen->at(), [this](int i) { screen->pick(i, _now); });
  }
}

void Menu::page_picture(Painter &p, Rect c) {
  struct Row {
    const char *title, *detail;
    bool *value; // (null: Hide static rows, a choice of three)
  };
  const Row rows[] = {
      {"Comb filter", "A sharper picture with no rainbow fringes on text and fine detail. Off saves processing", &_s.comb},
      {"Smooth lines", "A steady picture with clean diagonals instead of stair steps", &_s.smooth_lines},
      {"Fine lines", "Cleaner edges in motion, by the graphics chip. Needs Smooth lines", &_s.fine_lines},
      {"Hide static rows", "Rows destroyed by interference show the previous frame, for this long at most", nullptr},
      {"Weak signal recovery", "Brings lines and shapes out of the static. Off saves processing", &_s.weak_recovery},
      {"Noise filter", "Less colour speckle and grain in plain areas. Needs the comb filter", &_s.noise_filter},
      {"Sound filter", "Removes the fine vertical stripes that the video transmitter's sound adds", &_s.sound_trap},
      {"Auto levels", "Fits black and white to your camera, for more contrast. Best with one adapter", &_s.auto_levels},
      {"Vsync", "On: only complete frames. Off: each is drawn as it is decoded, for the least latency", &_s.vsync},
  };
  // The rows as far apart as the page has room for (setting_row's heights: a title, and the detail's lines)
  float words = 0;
  for (const Row &r : rows)
    words += dp(24) + dp(17) * static_cast<float>(p.wrap(r.detail, sp(12.5f), c.w - (r.value ? dp(50) : dp(80) * 3) - dp(20)).size());
  const float pad = std::clamp((c.h - words) / dp(2) / static_cast<float>(std::size(rows)), 0.f, 9.f);
  float y = c.y;
  for (size_t i = 0; i < std::size(rows); i++) {
    if (i > 0)
      divider(p, c, y);
    const Row &r = rows[i];
    y += r.value ? switch_row(p, c, y, r.title, r.detail, *r.value, [this, v = r.value](bool on) { *v = on, _s.save(), _a.picture(); }, pad)
                 : choice_row(p, c, y, r.title, r.detail, dp(80), {"Off", "1 frame", "2 frames"}, _s.hold_frames, [this](int n) { _s.hold_frames = n, _s.save(), _a.picture(); }, pad);
  }
}

void Menu::page_signal(Painter &p, Rect c, const MenuState &st) {
  float y = c.y + choice_row(p, c, c.y, "Gain", "Auto follows the signal's level", dp(80), {"Auto", "Manual"}, _s.gain_auto ? 0 : 1, [this](int i) { _s.gain_auto = i == 0, _s.save(), _a.gain(); });
  if (!_s.gain_auto) { // the gain itself: a slider, its value on the left
    divider(p, c, y);
    const float t = std::clamp(static_cast<float>(_s.gain_db) / static_cast<float>(std::max(1, st.gain_max)), 0.f, 1.f);
    y += slider(p, c, y, std::to_string(_s.gain_db) + " dB", t, 1 / static_cast<float>(std::max(1, st.gain_max)), [this, gmax = st.gain_max](float x) {
      const int g = static_cast<int>(std::lround(x * static_cast<float>(gmax)));
      if (g != _s.gain_db) {
        _s.gain_db = g;
        _a.gain();
      }
    });
  }
  adapter_rows(p, c, y, st);
}

float Menu::adapter_rows(Painter &p, Rect c, float y, const MenuState &st) {
  // (which one is on ELRS: the ELRS tab's Source; the second one's Off is digital's only; digital video has none for a card that cannot carry its link)
  for (const AdapterRow &r : st.adapters) {
    divider(p, c, y);
    const bool card = r.kind == AdapterRow::Kind::Card, tx = card && r.video && _s.tx_port == kCardPlace;
    const Job job = r.kind == AdapterRow::Kind::First ? Job::Picture : r.kind == AdapterRow::Kind::Elrs ? (_s.rx2 == Job::Elrs ? Job::Elrs : Job::Off) : !card ? (_s.digital || _s.rx2 == Job::Elrs ? _s.rx2 : Job::Picture) : tx || (!_s.digital && !r.elrs && _s.card == Job::Elrs) ? Job::Picture : _s.card; // (the last: in Analog it has the picture, whatever it does elsewhere)
    const std::string video = card && !st.tx_ports.empty() ? "Spare" : "Video"; // (Spare: beside one on USB)
    const bool choice = job != Job::Elrs && (card ? !_s.digital || r.video : _s.digital && r.kind == AdapterRow::Kind::Second);
    const std::string words = job == Job::Elrs ? "ELRS" : job == Job::Off || (card && !choice) ? "Off" : video;
    const float cw = choice ? dp(80) * 2 : p.width(words, sp(13.5f));
    const float rh = setting_row(p, c, y, r.title, r.detail, cw);
    const Rect at{c.x + c.w - cw, y + (rh - dp(kRowDp)) / 2, cw, dp(kRowDp)};
    if (!choice) {
      p.text(at.x, at.y + at.h / 2 + dp(4.5f), words, sp(13.5f), skin::kText2);
    } else {
      segmented(p, at, {"Off", video}, job == Job::Picture ? 1 : 0, [this, card, tx](int i) {
        (card ? _s.card : _s.rx2) = i == 1 ? Job::Picture : Job::Off;
        if (tx && i == 0)
          _s.tx_port.clear(); // (it has no job now: not the one that transmits)
        _s.save();
        _a.jobs();
      });
      _items.back().id = static_cast<int>(r.kind); // (one can go, and the next take its place)
    }
    y += rh;
  }
  return y;
}

// Where ExpressLRS comes from: off, the computer's own card, the second adapter, a receiver on a serial port; of these what is there
float Menu::elrs_source(Painter &p, Rect c, float y, const MenuState &st) {
  enum Of { kOff, kCard, kRx2, kUart };
  const Of now = _s.uart ? kUart : _s.rx2 == Job::Elrs ? kRx2 : _s.card == Job::Elrs ? kCard : kOff;
  std::vector<Of> of{kOff};
  std::vector<std::string> words{"Off"};
  const auto offer = [&](Of what, const char *word, bool there) {
    if (there || now == what)
      of.push_back(what), words.push_back(word);
  };
  bool card = false, rx2 = false, only = false, picture = false; // (picture: the card has it, and keeps it when another is the source)
  for (const AdapterRow &r : st.adapters) {
    rx2 |= r.kind == AdapterRow::Kind::Second, only |= r.kind == AdapterRow::Kind::Elrs;
    picture |= r.kind == AdapterRow::Kind::Card && !r.elrs && !_s.digital && !_s.simulator;
    // (not while it carries the digital link: that would be gone)
    card |= r.kind == AdapterRow::Kind::Card && r.elrs && !(_s.digital && r.video && (_s.tx_port == kCardPlace || st.tx_port == kCardPlace || (_s.card == Job::Picture && st.tx_ports.empty())));
  }
  offer(kCard, "Built-in", card);
  offer(kRx2, only ? "USB" : "RX2", rx2 || only);
  offer(kUart, "UART", true); // (also with none plugged in: once left it would be gone. Its words say so)
  const int at = static_cast<int>(std::find(of.begin(), of.end(), now) - of.begin());
  const float h = choice_row(p, c, y, _s.simulator ? "Radio" : "Source", st.elrs_note + (_s.digital && rx2 ? "\nOn the ground: RX2 on or off can stop the picture for about 10 s" : ""), dp(74), words, at, [this, of, picture](int i) {
    const Of to = of[static_cast<size_t>(i)];
    if (_s.uart != (to == kUart))
      _s.stick_link = -1; // (it was for the other's sticks)
    _s.uart = to == kUart;
    if (to == kRx2 || _s.rx2 == Job::Elrs)
      _s.rx2 = to == kRx2 ? Job::Elrs : Job::Picture;
    if (to == kCard || _s.card == Job::Elrs)
      _s.card = to == kCard ? Job::Elrs : picture ? Job::Picture : Job::Off;
    if (to == kCard && _s.tx_port == kCardPlace && !_s.simulator)
      _s.tx_port.clear(); // (never the one that transmits; the simulator's radio changes nothing of digital's)
    _s.save();
    _a.jobs();
  });
  _items.back().id = 0x10000; // (above the links' ids; what is there, too: when that changes, the mark goes)
  for (const Of o : of)
    _items.back().id |= 1 << o;
  return h;
}

// Where the sticks go for each step: two gimbals side by side, as on the picture (mode 2), and what it does
float Menu::stick_help(Painter &p, Rect c, float y, int hold) {
  struct Way {
    const char *what;
    std::string more;
    float x, y; // the right stick, 0..1 from its top left
    bool both = false; // ... or the other end
  };
  const float g = dp(34), gap = dp(5), dot = dp(8), each = c.w / 4, mid = 0.5f;
  const int big = sp(13.5f), small = sp(12);
  float x = c.x;
  for (const Way &w : {Way{"Open", "Hold " + std::to_string(hold) + " s", 0, 1}, Way{"Move", "", mid, 0, true}, Way{"Select", "", 1, mid}, Way{"Back", "", 0, mid}}) {
    const auto gimbal = [&](float left) { p.rect(left, y, g, g, skin::kFill, dp(6)), p.outline(left, y, g, g, skin::kStroke, dp(6), std::max(1.f, dp(1))); };
    const auto at = [&](float left, float u, float v, Rgba colour) { p.rect(left + dp(2) + u * (g - dot - dp(4)), y + dp(2) + v * (g - dot - dp(4)), dot, dot, colour, dot / 2); };
    gimbal(x), gimbal(x + g + gap);
    at(x, mid, 1, skin::kText);
    at(x + g + gap, w.x, w.y, skin::kOrange);
    if (w.both)
      at(x + g + gap, w.x, 1 - w.y, skin::kOrange);
    const float tx = x + 2 * g + gap + dp(9), ty = y + g / 2;
    const bool two = !w.more.empty();
    p.text(tx, ty + static_cast<float>(big) * 0.36f - (two ? dp(8) : 0), w.what, big, skin::kText);
    if (two)
      p.text(tx, ty + static_cast<float>(small) * 0.36f + dp(8), w.more, small, skin::kText2);
    x += each;
  }
  return g + dp(12);
}

float Menu::stick_rows(Painter &p, Rect c, float y, const MenuState &st) {
  divider(p, c, y);
  y += switch_row(p, c, y, "Ground OSD", "The ELRS link's figures and sticks on the picture", _s.ground_osd, [this](bool on) { _s.ground_osd = on, _s.save(); });
  divider(p, c, y);
  y += switch_row(p, c, y, "Stick control", st.stick_note, _s.stick_link >= 0, [this, waits = st.link_waits](bool on) {
    _s.stick_link = !on ? -1 : _s.uart ? 0 : waits ? -1 : _s.elrs_link; // (another link shown later does not take over; a receiver on a serial port has no id)
    _s.save();
  });
  if (_s.stick_link >= 0 && !(_s.simulator && !_s.uart && st.elrs.size() > 1)) // (several links in Sim: the room is theirs, to click one)
    y += stick_help(p, c, y, st.stick_hold);
  return y;
}

void Menu::page_line(Painter &p, Rect c, const MenuState &st) {
  float y = c.y;
  y += switch_row(p, c, y, "Stick line", _s.line && !st.line_note.empty() ? st.line_note : "The way your sticks turn you, longer with throttle", _s.line, [this](bool on) { _s.line = on, _s.save(); });
  divider(p, c, y);
  if (!_s.line)
    return;
  const auto set = [&](const std::string &words, int &what, int from, int to, int step) {
    y += slider(p, c, y, words, static_cast<float>(what - from) / static_cast<float>(to - from), static_cast<float>(step) / static_cast<float>(to - from), [this, &what, from, to, step](float t) {
      if (const int n = from + step * static_cast<int>(std::lround(t * static_cast<float>(to - from) / static_cast<float>(step))); n != what)
        what = n, _s.save();
    });
  };
  set("Camera " + std::to_string(_s.line_tilt) + "\xc2\xb0", _s.line_tilt, 0, 60, 1);
  set("Rates " + std::to_string(_s.line_rate), _s.line_rate, 200, 1200, 10);
  set("Hover " + std::to_string(_s.line_hover) + "%", _s.line_hover, 10, 70, 1);
  y += dp(14);
  for (const std::string &l : p.wrap(_s.simulator ? "As in the game: its camera's angle and its rates, degrees a second with a full stick. Its quad hovers at 30% throttle."
                                                  : "Your quad's: how far its camera looks up, how fast a full stick rolls it (degrees a second), and the throttle it hovers at.", sp(12.5f), c.w))
    p.text(c.x, y, l, sp(12.5f), skin::kText2), y += dp(17);
}

// Its game, and the radio as in the ELRS tab
void Menu::page_sim(Painter &p, Rect c, const MenuState &st) {
  float y = c.y;
  y += setting_row(p, c, y, "Game", st.sim_note, 0);
  divider(p, c, y);
  page_elrs(p, {c.x, y, c.w, c.y + c.h - y}, st);
}

void Menu::page_elrs(Painter &p, Rect c, const MenuState &st) {
  _s.elrs_page = true;
  float y = c.y;
  y += elrs_source(p, c, y, st);
  y = stick_rows(p, c, y, st);
  if (_s.uart) // (one receiver, one link)
    return;
  divider(p, c, y);
  y += text_row(p, c, y, "Your binding phrase", st.phrase_note, _s.phrase, "optional", _s.phrase.empty() ? std::function<void()>() : [this] { _s.phrase.clear(), _s.phrase_edits++; });
  // (a click puts it on the picture)
  const size_t rows = _items.size();
  link_rows(p, c, y, st.elrs, [this](int id) {
    _s.elrs_link = id, _s.phrase_over = _s.phrase_edits;
    _s.save();
  });
  for (size_t i = rows; i < _items.size(); i++)
    _items[i].hand = true;
}

int Menu::pointed(const std::vector<Item> &items) const {
  for (int i = static_cast<int>(items.size()) - 1; i >= _page; i--) // (the last drawn is on top, as for press())
    if (items[static_cast<size_t>(i)].r.in(_px, _py))
      return items[static_cast<size_t>(i)].id;
  return -1;
}

bool Menu::point(float x, float y) {
  if (_stepping && x >= 0 && _px >= 0) { // back from the steps, once it is moved: not by a touch of the table
    if (!open || _inside || _dropped || _typing || std::hypot(x - _px, y - _py) < dp(6))
      return false;
    _px = x, _py = y, _stepping = false;
    return true;
  }
  const int was = pointed(_items);
  _px = x, _py = y;
  return open && !_stepping && pointed(_items) != was;
}

void Menu::press(float x, float y) {
  if (!open)
    return;
  _key.clear(); // (typed and not entered)
  _dropped = _inside = _stepping = false, _shut_at = 0;
  _typing = nullptr; // (a click anywhere ends the typing; one on the field starts it again)
  for (auto it = _hits.rbegin(); it != _hits.rend(); ++it)
    if (it->r.in(x, y)) {
      it->act(x, y);
      break;
    }
}

void Menu::drag(float x) {
  if (_dragging)
    _dragging(x);
}

void Menu::release() {
  if (_dragging) {
    _dragging = nullptr;
    _s.save();
  }
}

bool Menu::key(unsigned code, bool shift, const char *typed, double now, bool pad) {
  _by = pad ? By::Pad : By::Keys;
  if (!open)
    return _typing = nullptr, false;
  if (_typing && (_tab == (_s.simulator ? 0 : elrs_tab()) || _typing == &_key)) { // a text field: every key
    std::string &t = *_typing;
    const bool key = _typing == &_key;
    const size_t was = t.size();
    if (code == KEY_ENTER || code == KEY_KPENTER || code == KEY_ESC || code == KEY_BACK) {
      _typing = nullptr;
      if (key) { // (Esc and Back: left as it was)
        if (code != KEY_ESC && code != KEY_BACK && !t.empty())
          _a.key(t);
        t.clear();
      }
    } else if (code == KEY_BACKSPACE) {
      if (!t.empty())
        t.pop_back();
    } else if (typed[0] >= (key ? 0x20 : 0x21) && typed[0] < 0x7F && !typed[1] && t.size() < (key ? 63 : 128)) // (ASCII; ExpressLRS's has no spaces)
      t += typed[0];
    if (!key && t.size() != was)
      _s.phrase_edits++;
    return true;
  }
  _typing = nullptr;
  _shut_at = 0;
  switch (code) {
  case KEY_UP: return nav(Nav::Up, now);
  case KEY_DOWN: return nav(Nav::Down, now);
  case KEY_BACK:
  case KEY_LEFT: return nav(Nav::Back, now);
  case KEY_RIGHT:
  case KEY_ENTER:
  case KEY_KPENTER: return nav(Nav::Select, now);
  default: break;
  }
  const bool inside = std::exchange(_inside, false), dropped = std::exchange(_dropped, false);
  if ((inside || dropped) && code == KEY_ESC)
    return true; // (only what was being chosen)
  if (code == KEY_ESC)
    open = false;
  else if (code == KEY_TAB)
    go((_tab + (shift ? _tabs - 1 : 1)) % _tabs), _focus = kOnTabs, _to_switch = false;
  else
    return false;
  return true;
}

} // namespace fpv
