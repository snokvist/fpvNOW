// SPDX-License-Identifier: GPL-2.0-only
#include "elrs_view.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "decode.h" // now_s
#include "osd.h"

namespace fpv {

std::string ElrsView::adapter_words(uint64_t dropped) const {
  return "Listens to " + std::to_string(links.channels()) + " of the 80 channels" + (links.followed >= 0 ? ", reads one link packet by packet" : "") + (dropped ? ", " + std::to_string(dropped) + " banks dropped" : "");
}

std::string ElrsView::deaf(const Settings &s) {
  return s.card != Job::Elrs && s.rx2 != Job::Elrs ? "Off" : std::string(s.card == Job::Elrs ? "The built-in Wi-Fi" : "The second adapter") + " does not listen now: Signal says why";
}

// The same figures for the HUD (numbers at the width of their longest: nothing beside them moves as they change)
static HudPanel hud(const ElrsLink &l, bool wired) {
  HudPanel h;
  char b[48];
  std::snprintf(b, sizeof b, wired ? "ELRS UART" : "ELRS %d Hz", l.rate);
  const std::string link = b;
  if (l.lost) {
    h.head = {"ELRS LOST", 2}, h.rows = {{{link}}};
    return h;
  }
  if (l.arm >= 0)
    h.head = l.arm ? Figure{"ARMED", 1} : Figure{"DISARMED"};
  const int level = !l.heard ? 0 : l.lq < 70 ? 2 : l.lq < 90 ? 1 : 0;
  const HudPanel::Bar quality{static_cast<float>(l.heard ? l.lq : l.seen) / 100, level};
  std::vector<Figure> row;
  if (l.battery) {
    std::snprintf(b, sizeof b, "%.1f", l.volts);
    h.big = {hud_number(b, l.most_volts >= 10 ? 4 : 3)}, h.unit = "V", h.bars[1] = quality;
    if (l.gauged) { // (else the flight controller does not know, and says 0)
      const int low = l.percent <= 10 ? 2 : l.percent <= 20 ? 1 : 0;
      h.beside = {std::to_string(l.percent) + "%", low}, h.bars[0] = {static_cast<float>(l.percent) / 100, low}, h.big.level = low;
    }
    row.push_back({(l.heard ? "LQ " + hud_number(l.lq, 3) : "Heard " + hud_number(l.seen, 3)) + "%", level});
  } else {
    h.big = {hud_number(l.heard ? l.lq : l.seen, 3), level}, h.unit = l.heard ? "% LQ" : "% heard", h.bars[0] = quality;
  }
  if (l.heard)
    row.push_back({hud_number(l.dbm, 4) + " dBm"});
  if (!l.mode.empty() && !l.mode_old)
    row.push_back({l.mode});
  if (!row.empty())
    h.rows.push_back(row);
  std::vector<Figure> last{{link}};
  if (l.battery && l.metered) {
    last.push_back({hud_number(l.mah, 4) + " mAh"});
    std::snprintf(b, sizeof b, "%.1f", l.amps);
    last.push_back({hud_number(b, 4) + " A"});
  }
  h.rows.push_back(last);
  return h;
}

void Flight::note(const ElrsLink &l, double now) {
  if (l.lost || l.steady_arm < 0)
    return;
  if (flies && (l.steady_arm == 0 || now - heard > 60)) // (its end was not heard: at least so long)
    was = heard - since, flies = false;
  if (now - heard > 60)
    stood = false;
  if (l.steady_arm == 0)
    stood = true;
  else if (stood && !flies)
    flies = true, since = now;
  heard = now;
}

std::string Flight::text(double now) const {
  const double s = flies ? now - since : stood ? was : -1;
  if (s < 0)
    return "";
  char b[24];
  std::snprintf(b, sizeof b, "%d:%02d", static_cast<int>(s) / 60, static_cast<int>(s) % 60);
  return b;
}

std::string ElrsView::not_acro(std::string mode) { // (Betaflight's and INAV's words. Behind them *, ! or ?: disarmed)
  if (mode != "!FS!")
    mode.erase(mode.find_last_not_of("*!?") + 1);
  for (const char *w : {"", "ACRO", "AIR", "MANU", "OK", "WAIT", "!ERR"}) // (the last three: how it stands on the ground, no mode)
    if (mode == w)
      return "";
  return mode;
}

void ElrsView::show(Overlay &o, Settings &s, const std::string &listens) {
  MenuState &m = o.menu;
  char b[96];
  const double now = now_s();
  if (const double t = steady_s(); t - _looked > 1)
    _looked = t, _ports = !CrsfSerial::ports().empty();
  m.elrs_tab = m.elrs_tab || _ports || s.uart;
  _uart.set(s.uart, s.stick_link == 0);
  const UartSticks::State uart = _uart.look(boot_s());
  const ElrsLink *wired = uart.link ? &*uart.link : nullptr;
  const bool listening = !listens.empty() && !s.uart;
  m.elrs_note = s.uart ? uart.words : listening ? listens : deaf(s);
  if (const int f = links.followed; listening && f >= 0) {
    std::snprintf(b, sizeof b, "Reads link %04X packet by packet.", f);
    m.elrs_note = b;
  }
  const std::vector<ElrsLink> ls = listening ? links.list() : std::vector<ElrsLink>{};
  if (listening)
    m.elrs_note += ls.empty() ? links.unread() ? " There seems to be a link at a rate that fpvNOW cannot read: F1000, F500, D500 or D250." : " Looking for links ..."
                               : s.simulator ? " Click yours to fly with it" : " Click the one to show";
  links.looked_at = s.elrs_page;
  // Its radio went from ExpressLRS 3 to 4, or back: the same phrase gives its link another number then (uid ^ 3, uid ^ 4 << 8)
  const auto heard = [&](int id) { return std::any_of(ls.begin(), ls.end(), [&](const ElrsLink &l) { return l.id == id && !l.lost; }); };
  if (const int was = s.elrs_link, now_is = was ^ (3 ^ 4 << 8); was >= 0 && !heard(was) && heard(now_is)) {
    s.elrs_link = now_is;
    if (s.stick_link == was)
      s.stick_link = now_is;
    s.save();
  }
  // the binding phrase: its link is "yours", and the one picked (saved once it is found), until another is clicked
  const bool by_phrase = !s.phrase.empty() && s.phrase_over != s.phrase_edits;
  uint64_t uid = 0;
  for (const uint8_t b : studio::elrs::uid_of_phrase(s.phrase))
    uid = uid << 8 | b;
  links.yours = s.phrase.empty() ? 0 : uid;
  const ElrsLink *mine = nullptr;
  if (!s.phrase.empty())
    for (const ElrsLink &l : ls) // (two numbers match, one for each version: one that is heard, and of two alike the one picked)
      if (studio::elrs::seed_matches(l.id, s.phrase) && (!mine || (mine->lost == l.lost ? l.id == s.elrs_link : mine->lost)))
        mine = &l;
  if (mine && by_phrase && s.elrs_link != mine->id) {
    s.elrs_link = mine->id;
    s.save();
  }
  // (Sim, and it was not heard yet: a link picked before does not fly meanwhile. It stays picked, for when the phrase is gone)
  const bool waits = s.simulator && by_phrase && !(s.elrs_link >= 0 && studio::elrs::seed_matches(static_cast<uint16_t>(s.elrs_link), s.phrase));
  links.wanted = waits ? ElrsLinks::kNobody : s.elrs_link, m.link_waits = waits;
  if (s.phrase.empty())
    m.phrase_note = "Finds and shows your own link. Forgotten when fpvNOW ends";
  else if (mine)
    m.phrase_note = "It matches the " + std::to_string(mine->rate) + " Hz link, marked \"yours\"";
  else
    m.phrase_note = "It marks your link \"yours\" once that is found";
  if (s.stick_link >= 0)
    std::snprintf(b, sizeof b, "Link %04X moves", s.stick_link);
  if (s.uart)
    std::snprintf(b, sizeof b, "The receiver moves");
  m.stick_note = !s.uart && s.stick_link < 0 && (waits || s.elrs_link < 0) ? "First pick your link below"
                                                      : (s.stick_link < 0 ? std::string("Your radio moves") : b) + " this menu while disarmed";
  const ElrsLink *pick = wired, *steers = nullptr;
  const int shown = s.simulator ? links.flown() : s.elrs_link; // (Sim: the one that flies the game, or none)
  for (const ElrsLink &l : ls) {
    if (l.id == s.stick_link)
      steers = &l;
    if (shown >= 0 || (s.simulator && !s.uart) ? l.id == shown : !l.lost && (!pick || l.seen > pick->seen))
      pick = &l;
  }
  if (s.uart || (steers && now - steers->mode_at > 5)) // (nothing says now that the quad stands: stick_nav.h)
    m.stick_hold = StickNav::kLandedS, m.stick_note += ", once the throttle was low for " + std::to_string(StickNav::kLandedS) + " s";
  o.nav = _air.step(steers, now), m.stick_wait = _air.wait();
  if (s.uart)
    o.nav = uart.nav, m.stick_wait = uart.wait;
  if (pick && (wired || s.elrs_link >= 0) && !pick->lost && pick->steady_arm >= 0) // (none picked: it could be another pilot's)
    o.armed = pick->steady_arm == 1, m.arm_heard = true;
  if (!s.simulator && s.line) { // (only of one that is surely the pilot's own; the mode it said last counts, also when that is a while ago)
    const bool own = pick && (wired || s.elrs_link >= 0), hides = own && !not_acro(pick->mode).empty(), told = pick && (pick->mode.rfind("ACRO", 0) == 0 || pick->mode.rfind("AIR", 0) == 0);
    if (own && !pick->lost && pick->steady_arm >= 0 && pick->steady[0] >= 0 && pick->sticks_at != _line_at) {
      RcChannels c;
      c.heard = true;
      for (size_t i = 0; i < 4; i++)
        c.ch[i] = static_cast<uint16_t>(172 + pick->steady[i] * 1639 / 1023);
      c.ch[4] = pick->steady_arm == 1 && !hides ? 1792 : 191;
      line.put(c, steady_s(), true), _line_at = pick->sticks_at;
    }
    m.line_note = !own ? "Hidden: it needs your own link, picked on the ELRS page" : hides ? "Hidden: your quad flies in " + not_acro(pick->mode) + ", not in acro" : !told ? "For acro only. Your quad has not said its flight mode" : "";
  }
  if (wired)
    _air.flights[wired->id].note(*wired, boot_s());
  if (listening || wired) {
    for (const ElrsLink &l : ls) {
      _air.flights[l.id].note(l, boot_s());
      std::snprintf(b, sizeof b, "Link %04X \xc2\xb7 %d Hz%s", l.id, l.rate, &l == mine ? " \xc2\xb7 yours" : "");
      std::string d;
      if (l.lost) {
        d = "Not heard for a while";
      } else {
        // (beside the one that is followed the others are heard a part of the time: how much of them says nothing)
        const int f = links.followed;
        d = f < 0 || f == l.id ? "Heard " + std::to_string(l.seen) + "% of its packets" : "Heard";
        if (!std::isnan(l.db))
          d += ", " + std::to_string(static_cast<int>(std::lround(l.db))) + " dB";
        if (l.heard)
          d += " \xc2\xb7 its receiver: " + std::to_string(l.dbm) + " dBm, LQ " + std::to_string(l.lq) + "%";
        if (l.battery) {
          char v[24];
          std::snprintf(v, sizeof v, " \xc2\xb7 %.1f V", l.volts);
          d += v;
        }
        if (!l.mode.empty() && !l.mode_old)
          d += " \xc2\xb7 " + l.mode;
      }
      m.elrs.push_back({l.id, b, d, &l == pick});
    }
    if (pick) {
      std::snprintf(b, sizeof b, wired ? "ELRS UART" : "ELRS %d Hz", pick->rate);
      o.osd.push_back(pick->lost ? Figure{"ELRS lost", 2} : Figure{b});
      o.quad = hud(*pick, wired);
      const Flight &f = _air.flights[pick->id];
      const std::string time = f.text(boot_s());
      if (!time.empty())
        o.quad.time = f.flies ? time : "\xc2\xb7 FLIGHT " + time;
      if (pick->lost && f.flies)
        o.osd.push_back({"Armed " + time, 1});
      if (!pick->lost && s.hud && s.hud_moves) // (each one the middle of its last three: one read wrong moves nothing)
        std::copy(pick->steady, pick->steady + 4, o.lean.begin());
      if (!pick->lost) {
        if (pick->heard) {
          std::snprintf(b, sizeof b, "%s%3d%% %s%4d dBm", osd::kLq.c_str(), pick->lq, osd::kRssi.c_str(), pick->dbm);
          o.osd.push_back({b, pick->lq < 70 ? 2 : pick->lq < 90 ? 1 : 0});
        } else {
          std::snprintf(b, sizeof b, "Heard %3d%%", pick->seen);
          o.osd.push_back({b});
        }
        if (pick->battery) {
          std::snprintf(b, sizeof b, pick->percent > 0 ? "%4.1f%s %3d%%" : "%4.1f%s", pick->volts, osd::kVolt.c_str(), pick->percent);
          o.osd.push_back({osd::battery(pick->percent) + b});
        }
        if (!pick->mode.empty() && !pick->mode_old)
          o.osd.push_back({pick->mode});
        if (pick->arm >= 0)
          o.osd.push_back(pick->arm ? Figure{f.flies ? "Armed " + time : "Armed", 1} : Figure{"Disarmed"});
        if (!f.flies && !time.empty())
          o.osd.push_back({"Flight " + time});
        if (pick->sticks[0] >= 0)
          std::copy(pick->sticks, pick->sticks + 4, o.sticks.begin());
      }
    } else if (shown >= 0) {
      std::snprintf(b, sizeof b, "ELRS %04X not heard", shown);
      o.osd.push_back({b, 1});
      o.quad.rows = {{{b, 1}}};
    }
  }
  if (!s.ground_osd)
    o.osd.clear(), o.quad = {}, o.sticks = {-1, -1, -1, -1};
}

void ElrsView::log(double t) {
  std::fprintf(stderr, "%5.1f s ELRS: %d channels in the span\n", t, links.channels());
  for (const ElrsLink &l : links.list())
    std::fprintf(stderr, "  link %04X %d Hz: seen %d%%, %.0f dB%s; sticks %d %d %d %d, arm %d; receiver %s %d dBm LQ %d; %.1f V; mode '%s'; leaves out 1 in %d\n", l.id,
                 l.rate, l.seen, l.db, l.lost ? ", LOST" : "", l.sticks[0], l.sticks[1], l.sticks[2], l.sticks[3], l.arm,
                 l.heard ? "heard" : "-", l.dbm, l.lq, l.volts, l.mode.c_str(), l.ratio);
}

} // namespace fpv
