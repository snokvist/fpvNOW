// SPDX-License-Identifier: GPL-2.0-only
#include "settings.h"

#include <sys/stat.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <nlohmann/json.hpp>

namespace fpv {

namespace {

// j[key] into v, if it is there and of v's type (one that is not keeps the default, the others are read all the same)
template <class T> void get(const nlohmann::json &j, const char *key, T &v) {
  try {
    v = j.value(key, v);
  } catch (const nlohmann::json::exception &) {
    std::fprintf(stderr, "settings: %s is not what it should be\n", key);
  }
}

const char *job_name(Job j) { return j == Job::Off ? "off" : j == Job::Elrs ? "elrs" : "picture"; }
Job job_of(const std::string &s) { return s == "off" ? Job::Off : s == "elrs" ? Job::Elrs : Job::Picture; }

const char *info_name(Info i) { return i == Info::None ? "none" : i == Info::Minimal ? "minimal" : "full"; }

} // namespace

std::string config_dir() {
  if (const char *x = std::getenv("XDG_CONFIG_HOME"); x && *x)
    return std::string(x) + "/fpvnow";
  const char *home = std::getenv("HOME");
  return std::string(home ? home : ".") + "/.config/fpvnow";
}

Settings Settings::load() {
  Settings s;
  std::ifstream in(config_dir() + "/settings.json");
  if (!in)
    return s;
  try {
    const nlohmann::json j = nlohmann::json::parse(in);
    get(j, "digital", s.digital);
    get(j, "channel_mhz", s.channel_mhz);
    std::string band(1, s.band), info = info_name(s.info);
    get(j, "band", band);
    for (const Band &b : bands())
      if (!band.empty() && band[0] == b.letter)
        s.band = b.letter;
    bool sticks = false;
    get(j, "sim_sticks", sticks);
    s._away.stick_link = sticks ? 0 : -1;
    std::string from = "uart"; // (where the simulator has its sticks from)
    get(j, "sim_elrs", from), get(j, "sim_stick_link", s._away.stick_link), get(j, "sim_elrs_link", s._away.elrs_link);
    s._away.uart = from == "uart", s._away.rx2 = from == "usb" ? Job::Elrs : Job::Picture, s._away.card = from == "card" ? Job::Elrs : Job::Off;
    if (s._away.uart != (s._away.stick_link == 0))
      s._away.stick_link = -1; // (another source's)
    get(j, "wide", s.wide);
    get(j, "info", info);
    s.info = info == "none" ? Info::None : info == "minimal" ? Info::Minimal : Info::Full;
    s.ground_osd = s.info != Info::None; // (a file from before the switch: None hid these figures too)
    get(j, "ground_osd", s.ground_osd);
    get(j, "hud", s.hud);
    get(j, "hud_moves", s.hud_moves);
    for (OwnSettings *o : {static_cast<OwnSettings *>(&s), &s._away}) {
      const std::string of = o == &s._away ? "sim_" : "";
      get(j, (of + "stick_line").c_str(), o->line), get(j, (of + "line_tilt").c_str(), o->line_tilt), get(j, (of + "line_rate").c_str(), o->line_rate), get(j, (of + "line_hover").c_str(), o->line_hover);
      o->line_tilt = std::clamp(o->line_tilt, 0, 60), o->line_rate = std::clamp(o->line_rate, 200, 1200), o->line_hover = std::clamp(o->line_hover, 10, 70);
    }
    get(j, "comb", s.comb);
    get(j, "smooth_lines", s.smooth_lines);
    bool hold = true; // (a file from when it was a switch)
    get(j, "hold_torn", hold);
    s.hold_frames = hold ? 2 : 0;
    get(j, "hold_frames", s.hold_frames);
    s.hold_frames = std::clamp(s.hold_frames, 0, 2);
    get(j, "weak_recovery", s.weak_recovery);
    get(j, "noise_filter", s.noise_filter);
    get(j, "fine_lines", s.fine_lines);
    get(j, "sound_trap", s.sound_trap);
    get(j, "auto_levels", s.auto_levels);
    get(j, "vsync", s.vsync);
    get(j, "screen_w", s.screen_w), get(j, "screen_h", s.screen_h), get(j, "screen_hz", s.screen_hz);
    if (s.screen_w <= 0 || s.screen_h <= 0 || !(s.screen_hz > 0))
      s.screen_w = s.screen_h = 0, s.screen_hz = 0;
    get(j, "rec_on_arm", s.rec_on_arm);
    get(j, "gain_auto", s.gain_auto);
    get(j, "gain_db", s.gain_db);
    std::string rx2 = job_name(s.rx2), card = job_name(s.card);
    get(j, "rx2", rx2);
    get(j, "mt", card); // (its name from when there was one kind)
    s.rx2 = job_of(rx2);
    s.card = job_of(card);
    if (s.rx2 == Job::Elrs && s.card == Job::Elrs)
      s.card = Job::Picture;
    get(j, "elrs_uart", s.uart);
    if (s.rx2 == Job::Elrs || s.card == Job::Elrs)
      s.uart = false;
    get(j, "elrs_link", s.elrs_link);
    get(j, "stick_link", s.stick_link);
    if (s.uart != (s.stick_link == 0))
      s.stick_link = -1; // (another source's)
    get(j, "camera_id", s.camera_id);
    get(j, "camera_channel", s.camera_channel);
    get(j, "camera_width", s.camera_width);
    s.camera_width = s.camera_width == 10 ? 10 : 20;
    get(j, "retransmit", s.retransmit);
    get(j, "tx_qdb", s.tx_qdb);
    get(j, "tx_port", s.tx_port);
    get(j, "sound", s.sound);
    s.tx_qdb = std::clamp(s.tx_qdb, -127, 0);
  } catch (const std::exception &e) { // (a file that does not read: the defaults, and it is written over at the next set)
    std::fprintf(stderr, "settings: %s\n", e.what());
  }
  return s;
}

void Settings::save() const {
  const std::string d = config_dir();
  mkdir(d.substr(0, d.rfind('/')).c_str(), 0700);
  mkdir(d.c_str(), 0700);
  const OwnSettings &real = simulator ? _away : *this, &sim = simulator ? *this : _away;
  const nlohmann::json j = {{"digital", real.digital}, {"channel_mhz", real.channel_mhz}, {"band", std::string(1, real.band)}, {"sim_sticks", sim.uart && sim.stick_link == 0 /* (for a version from before) */}, {"sim_stick_link", sim.stick_link}, {"sim_elrs_link", sim.elrs_link},
                            {"sim_elrs", sim.uart ? "uart" : sim.rx2 == Job::Elrs ? "usb" : sim.card == Job::Elrs ? "card" : "off"},
                            {"wide", real.wide}, {"info", info_name(info)}, {"ground_osd", ground_osd}, {"hud", hud}, {"hud_moves", hud_moves}, 
                            {"stick_line", real.line}, {"line_tilt", real.line_tilt}, {"line_rate", real.line_rate}, {"line_hover", real.line_hover},
                            {"sim_stick_line", sim.line}, {"sim_line_tilt", sim.line_tilt}, {"sim_line_rate", sim.line_rate}, {"sim_line_hover", sim.line_hover},
                            {"comb", comb}, {"smooth_lines", smooth_lines}, {"hold_frames", hold_frames}, {"hold_torn", hold_frames > 0 /* (for a version from before) */},
                            {"weak_recovery", weak_recovery}, {"noise_filter", noise_filter}, {"fine_lines", fine_lines}, {"sound_trap", sound_trap}, {"auto_levels", auto_levels}, {"vsync", vsync}, {"screen_w", screen_w}, {"screen_h", screen_h}, {"screen_hz", screen_hz},
                            {"rec_on_arm", rec_on_arm}, {"gain_auto", gain_auto}, {"gain_db", gain_db}, {"rx2", job_name(real.rx2)}, {"mt", job_name(real.card)}, {"elrs_uart", real.uart},
                            {"elrs_link", real.elrs_link}, {"stick_link", real.stick_link}, {"camera_id", camera_id}, {"camera_channel", camera_channel}, {"camera_width", camera_width},
                            {"retransmit", retransmit}, {"tx_qdb", tx_qdb}, {"tx_port", tx_port}, {"sound", sound}};
  const std::string tmp = d + "/settings.json.tmp";
  {
    std::ofstream out(tmp);
    out << j.dump(2) << "\n";
    out.close(); // (what is still in its buffer is written only now)
    if (!out) { // (a full disk: the file there is stays as it is)
      std::fprintf(stderr, "settings: not saved, %s could not be written\n", tmp.c_str());
      std::remove(tmp.c_str());
      return;
    }
  }
  std::rename(tmp.c_str(), (d + "/settings.json").c_str());
}

const std::vector<Band> &bands() {
  static const std::vector<Band> b = {{'R', "Raceband"}, {'F', "Fatshark"}, {'A', "Boscam A"},
                                      {'B', "Boscam B"}, {'E', "Boscam E"}, {'L', "Lowband"}};
  return b;
}

std::vector<Channel> channels_of(char band) {
  static const std::map<char, std::vector<int>> table = {
      {'A', {5865, 5845, 5825, 5805, 5785, 5765, 5745, 5725}}, {'B', {5733, 5752, 5771, 5790, 5809, 5828, 5847, 5866}},
      {'E', {5705, 5685, 5665, 5645, 5885, 5905, 5925, 5945}}, {'F', {5740, 5760, 5780, 5800, 5820, 5840, 5860, 5880}},
      {'R', {5658, 5695, 5732, 5769, 5806, 5843, 5880, 5917}}, {'L', {5362, 5399, 5436, 5473, 5510, 5547, 5584, 5621}}};
  std::vector<Channel> out;
  if (auto it = table.find(band); it != table.end())
    for (size_t i = 0; i < it->second.size(); i++)
      out.push_back({band, static_cast<int>(i + 1), it->second[i]});
  return out;
}

const Channel *channel_at(int mhz, char prefer) {
  static std::vector<Channel> all;
  if (all.empty())
    for (const Band &b : bands())
      for (const Channel &c : channels_of(b.letter))
        all.push_back(c);
  const Channel *best = nullptr;
  for (const Channel &c : all) {
    const int d = std::abs(c.mhz - mhz);
    if (d > 4)
      continue;
    if (!best || d < std::abs(best->mhz - mhz) || (d == std::abs(best->mhz - mhz) && c.band == prefer))
      best = &c;
  }
  return best;
}

void Settings::set_mode(int m) {
  if ((m == 2) != simulator) {
    std::swap(static_cast<OwnSettings &>(*this), _away), simulator = !simulator;
    if (simulator) // (--mhz was for once)
      channel_mhz = kSimMhz, band = 'R';
  }
  if (!simulator)
    digital = m == 1;
}

void Settings::watch(double mhz) {
  const Channel *ch = channel_at(static_cast<int>(std::lround(mhz)), band);
  channel_mhz = ch ? ch->mhz : static_cast<int>(std::lround(mhz));
  if (ch)
    band = ch->band;
  save();
}

} // namespace fpv
