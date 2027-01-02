// SPDX-License-Identifier: GPL-2.0-only
// Everything the menu sets, kept across launches ($XDG_CONFIG_HOME/fpvnow/settings.json, else ~/.config/...): read
// at start, written as soon as one is set. fpvDROID's settings (Settings.kt), those that apply here.
#pragma once
#include <string>
#include <vector>

namespace fpv {

enum class Info { None, Minimal, Full }; // the full-screen picture's figures
enum class Job { Off, Picture, Elrs };   // an adapter's (the first 8812BU's: always the picture)

struct OwnSettings { // what a simulator has of its own: these are those of the one that is on
  bool digital = false; // a waybeam-now camera's video, not an analog channel
  int channel_mhz = 0; // 0: none picked yet
  char band = 'R';
  bool wide = false; // the camera's shape: false 4:3, true 16:9
  bool uart = false; // ExpressLRS from a receiver on a serial port (crsf_serial.h): then no adapter is on Elrs
  // the adapters' jobs: the second USB adapter's (Off: digital's only; the simulator's: Elrs, or not used), the computer's own card's; one at most on Elrs
  Job rx2 = Job::Picture, card = Job::Off;
  int stick_link = -1; // (0: the receiver on a serial port) the one whose sticks move through the menu while it is disarmed (stick_nav.h); -1: none
  // ExpressLRS: the link whose figures are on the picture (the simulator's: that flies): its id (ElrsLink::id); -1: none chosen, the one heard best
  int elrs_link = -1;
  // the stick line (stick_line.h): on, and for its quad: the camera's angle up, degrees; how fast a full stick turns it, degrees a second; the throttle it hovers
  // at, %. As the game has them to begin with
  bool line = false;
  int line_tilt = 25, line_rate = 670, line_hover = 30;
  int phrase_over = -1; // Settings::phrase_edits when a link was clicked last: with no edit since, that one goes, not the phrase's. Not saved, as the phrase
};

struct Settings : OwnSettings {
  // A simulator in place of a receiver (sim_card.h): as analog, always on kSimMhz, in its camera's shape, its sticks from a receiver on a serial
  // port or, over the air, by an adapter (rx2, card: no picture needs one there). Not saved: fpvNOW starts with the real ones
  bool simulator = false;
  static constexpr int kSimMhz = 5806; // (R5)
  int mode() const { return simulator ? 2 : digital ? 1 : 0; } // as the menu has them
  void set_mode(int m); // (what the simulator has of its own is put away, and what the others had is back)
  // view
  Info info = Info::Full; // (the receiver's figures)
  bool hud = true;        // the figures' style: the HUD's panels (hud.h), or OSD characters (osd.h)
  bool hud_moves = true;  // ... which lean with the sticks (an ExpressLRS link's)
  bool ground_osd = true; // the flight figures fpvNOW draws itself, from the ExpressLRS link (an analog OSD is in the picture)
  // picture
  bool comb = true, smooth_lines = true;
  int hold_frames = 2; // rows destroyed by interference show the previous frame, for so many frames in a row at most; 0: never
  bool weak_recovery = true, noise_filter = true, auto_levels = false;
  bool fine_lines = false; // the lines between made up by a small network on the graphics chip (fine_lines.h); with smooth_lines
  bool sound_trap = true; // the transmitter's sound carrier taken out of the picture (sound_trap.h)
  int screen_w = 0, screen_h = 0; // the screen's size and rate, where fpvNOW sets them (screen_mode.h); 0: by itself
  double screen_hz = 0;
  bool vsync = false; // each picture shown whole, paced by the compositor; off: drawn as it is decoded
  bool rec_on_arm = false; // REC by itself while the quad is armed (record_on_arm.h)
  // signal
  bool gain_auto = true; // automatic gain (fpvNOW's for the 8812BUs: Adapter::steer_gain); else gain_db
  int gain_db = 20;       // Manual's; also where Auto starts, scans and ExpressLRS
  // ExpressLRS: the binding phrase typed in the ELRS tab: marks the link it gives "yours" and puts it on the picture. Kept until
  // fpvNOW ends, never saved
  std::string phrase;
  int phrase_edits = 0; // how often it was changed (Menu)
  bool elrs_page = false; // the list of links is on the screen (Menu). Not saved
  // digital video: the camera (its link id, its Wi-Fi channel), whether lost video is sent again (then this end transmits),
  // the transmit power in quarter dB under the adapter's own
  int camera_id = 0, camera_channel = 0; // (0: none picked yet)
  int camera_width = 20; // ... and its channel's, MHz: 20 or 10
  bool retransmit = true;
  int tx_qdb = 0;
  std::string tx_port; // the adapter that carries the link, so the one that transmits: a USB one by its port (Plugged::place), kCardPlace: the computer's own card; "": none chosen
  bool sound = true; // the camera's or the video transmitter's, played

  void watch(double mhz); // channel_mhz: mhz's channel (and band) where it is one, else mhz; saved
  static Settings load();
  void save() const;

private:
  OwnSettings _away{false, kSimMhz, 'R', false, true, Job::Picture, Job::Off, -1, -1, false, 25, 670, 30, -1}; // the simulator's while a real one is on, and the other way round
};

std::string config_dir(); // where the settings are

// A standard analog 5.8 GHz channel (fpvDROID's table: Settings.kt Channels, native/dsp/spectrum.cpp)
struct Channel {
  char band;
  int number, mhz;
  std::string name() const { return std::string(1, band) + std::to_string(number); }
};
struct Band {
  char letter;
  const char *name;
};
const std::vector<Band> &bands();               // in the picker's order (Raceband first: by far the most common)
std::vector<Channel> channels_of(char band);    // its eight
const Channel *channel_at(int mhz, char prefer); // the channel this frequency is (within 4 MHz), prefer's on a tie

} // namespace fpv
