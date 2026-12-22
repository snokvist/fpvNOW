// SPDX-License-Identifier: GPL-2.0-only
#include "settings.h"

#include <sys/stat.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <nlohmann/json.hpp>

namespace fpv {

namespace {

std::string dir() {
  if (const char *x = std::getenv("XDG_CONFIG_HOME"); x && *x)
    return std::string(x) + "/fpvnow";
  const char *home = std::getenv("HOME");
  return std::string(home ? home : ".") + "/.config/fpvnow";
}

const char *info_name(Info i) { return i == Info::None ? "none" : i == Info::Minimal ? "minimal" : "full"; }

} // namespace

Settings Settings::load() {
  Settings s;
  std::ifstream in(dir() + "/settings.json");
  if (!in)
    return s;
  try {
    const nlohmann::json j = nlohmann::json::parse(in);
    s.channel_mhz = j.value("channel_mhz", s.channel_mhz);
    const std::string band = j.value("band", std::string(1, s.band));
    for (const Band &b : bands())
      if (!band.empty() && band[0] == b.letter)
        s.band = b.letter;
    s.wide = j.value("wide", s.wide);
    const std::string info = j.value("info", std::string(info_name(s.info)));
    s.info = info == "none" ? Info::None : info == "minimal" ? Info::Minimal : Info::Full;
    s.comb = j.value("comb", s.comb);
    s.smooth_lines = j.value("smooth_lines", s.smooth_lines);
    s.hold_torn = j.value("hold_torn", s.hold_torn);
    s.vsync = j.value("vsync", s.vsync);
    s.gain_auto = j.value("gain_auto", s.gain_auto);
    s.gain_db = j.value("gain_db", s.gain_db);
  } catch (const std::exception &e) { // (a file that does not read: the defaults, and it is written over at the next set)
    std::fprintf(stderr, "settings: %s\n", e.what());
  }
  return s;
}

void Settings::save() const {
  const std::string d = dir();
  mkdir(d.substr(0, d.rfind('/')).c_str(), 0700);
  mkdir(d.c_str(), 0700);
  const nlohmann::json j = {{"channel_mhz", channel_mhz}, {"band", std::string(1, band)}, {"wide", wide}, {"info", info_name(info)},
                            {"comb", comb}, {"smooth_lines", smooth_lines}, {"hold_torn", hold_torn}, {"vsync", vsync},
                            {"gain_auto", gain_auto}, {"gain_db", gain_db}};
  const std::string tmp = d + "/settings.json.tmp";
  {
    std::ofstream out(tmp);
    out << j.dump(2) << "\n";
    if (!out)
      return;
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

} // namespace fpv
