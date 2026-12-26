// SPDX-License-Identifier: GPL-2.0-only
#include "elrs_view.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "decode.h" // now_s
#include "osd.h"

namespace fpv {

std::string ElrsView::adapter_words(uint64_t dropped) const {
  return "Listens to " + std::to_string(links.channels()) + " of the 80 channels" + (dropped ? ", " + std::to_string(dropped) + " banks dropped" : "");
}

std::string ElrsView::deaf(const Settings &s) {
  return s.card != Job::Elrs && s.rx2 != Job::Elrs ? "Off" : std::string(s.card == Job::Elrs ? "The built-in Wi-Fi" : "The second adapter") + " does not listen now: Signal says why";
}

void ElrsView::show(Overlay &o, Settings &s, const std::string &listens) {
  MenuState &m = o.menu;
  char b[96];
  const double now = now_s();
  if (const double t = steady_s(); t - _looked > 1)
    _looked = t, _ports = !CrsfSerial::ports().empty();
  m.uart = _ports || s.uart, m.elrs_tab = m.elrs_tab || m.uart;
  _uart.set(s.uart, s.stick_link == 0);
  const UartSticks::State uart = _uart.look(now);
  const ElrsLink *wired = uart.link ? &*uart.link : nullptr;
  const bool listening = !listens.empty() && !s.uart;
  m.elrs_note = s.uart ? uart.words : listening ? listens : deaf(s);
  const std::vector<ElrsLink> ls = listening ? links.list() : std::vector<ElrsLink>{};
  if (listening)
    m.elrs_note += ls.empty() ? " Looking for links ..."
                               : " Click the one to show";
  // the binding phrase: its link is "yours", and put on the picture when it is found (or the phrase is typed)
  const ElrsLink *mine = nullptr;
  if (!s.phrase.empty())
    for (const ElrsLink &l : ls)
      if (studio::elrs::seed_matches(l.id, s.phrase))
        mine = &l;
  if (mine && mine->id != _mine_was && s.elrs_link != mine->id) {
    s.elrs_link = mine->id;
    s.save();
  }
  _mine_was = mine ? mine->id : -1;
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
  m.stick_note = !s.uart && s.stick_link < 0 && s.elrs_link < 0 ? "First pick your link below"
                                                      : (s.stick_link < 0 ? std::string("Your radio moves") : b) + " this menu while disarmed";
  const ElrsLink *pick = wired, *steers = nullptr;
  for (const ElrsLink &l : ls) {
    if (l.id == s.stick_link)
      steers = &l;
    if (s.elrs_link >= 0 ? l.id == s.elrs_link : !l.lost && (!pick || l.seen > pick->seen))
      pick = &l;
  }
  if (s.uart || (steers && now - steers->mode_at > 5)) // (nothing says now that the quad stands: stick_nav.h)
    m.stick_hold = StickNav::kLandedS, m.stick_note += ", once the throttle was low for " + std::to_string(StickNav::kLandedS) + " s";
  o.nav = _sticks.step(steers, now), m.stick_wait = _sticks.wait();
  if (s.uart)
    o.nav = uart.nav, m.stick_wait = uart.wait;
  if (listening || wired) {
    for (const ElrsLink &l : ls) {
      std::snprintf(b, sizeof b, "Link %04X \xc2\xb7 %d Hz%s", l.id, l.rate, &l == mine ? " \xc2\xb7 yours" : "");
      std::string d;
      if (l.lost) {
        d = "Not heard for a while";
      } else {
        d = "Heard " + std::to_string(l.seen) + "% of its packets";
        if (!std::isnan(l.db))
          d += ", " + std::to_string(static_cast<int>(std::lround(l.db))) + " dB";
        if (l.heard)
          d += " \xc2\xb7 its receiver: " + std::to_string(l.dbm) + " dBm, LQ " + std::to_string(l.lq) + "%";
        if (l.battery) {
          char v[24];
          std::snprintf(v, sizeof v, " \xc2\xb7 %.1f V", l.volts);
          d += v;
        }
        if (!l.mode.empty())
          d += " \xc2\xb7 " + l.mode;
      }
      m.elrs.push_back({l.id, b, d, &l == pick});
    }
    if (pick) {
      std::snprintf(b, sizeof b, wired ? "ELRS UART" : "ELRS %d Hz", pick->rate);
      o.osd.push_back(pick->lost ? Figure{"ELRS lost", 2} : Figure{b});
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
        if (!pick->mode.empty())
          o.osd.push_back({pick->mode});
        if (pick->arm >= 0)
          o.osd.push_back(pick->arm ? Figure{"Armed", 1} : Figure{"Disarmed"});
        if (pick->sticks[0] >= 0)
          std::copy(pick->sticks, pick->sticks + 4, o.sticks.begin());
      }
    } else if (s.elrs_link >= 0) {
      std::snprintf(b, sizeof b, "ELRS %04X not heard", s.elrs_link);
      o.osd.push_back({b, 1});
    }
  }
  if (!s.ground_osd)
    o.osd.clear(), o.sticks = {-1, -1, -1, -1};
}

void ElrsView::log(double t) {
  std::fprintf(stderr, "%5.1f s ELRS: %d channels in the span\n", t, links.channels());
  for (const ElrsLink &l : links.list())
    std::fprintf(stderr, "  link %04X %d Hz: seen %d%%, %.0f dB%s; sticks %d %d %d %d, arm %d; receiver %s %d dBm LQ %d; %.1f V; mode '%s'\n", l.id,
                 l.rate, l.seen, l.db, l.lost ? ", LOST" : "", l.sticks[0], l.sticks[1], l.sticks[2], l.sticks[3], l.arm,
                 l.heard ? "heard" : "-", l.dbm, l.lq, l.volts, l.mode.c_str());
}

} // namespace fpv
