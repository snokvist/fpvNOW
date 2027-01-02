// SPDX-License-Identifier: GPL-2.0-only
// The menu: fpvDROID's (MenuView.kt), drawn here with the Painter. Over a black screen: a rail on the left (the tabs,
// and at its foot the picture, small, with the status dot and headline over its top left: a click on it closes the
// menu), the chosen tab's settings on the right in a card, and the status line along the top, EXIT at its end. It
// changes the Settings itself (and saves them) and tells its Actions which kind of thing changed; it knows nothing
// of the radio. The tabs that apply here: Channel (band, the eight channels, Update and what a scan found), View, Picture,
// Signal (the gain, and each adapter: its figures and its job); and with a second adapter or the MediaTek card, ELRS
// (the binding phrase, the links heard, one chosen for the picture's figures).
// Drawn anew each frame (immediate mode): what can be clicked is noted as it is drawn and looked up on a press.
#pragma once
#include <algorithm>
#include <array>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "painter.h"
#include "propwash.h"
#include "screen_mode.h"
#include "settings.h"

namespace fpv {

struct Found { // a signal a scan found (fpvDROID's Found)
  double mhz;
  float snr_db;
  bool operator==(const Found &) const = default;
};

struct AdapterRow { // an adapter in the Signal tab: its name, its figures, and the jobs it can be given
  enum class Kind { First, Second, Card, Elrs } kind; // (Elrs: one that can do nothing else) the first 8812BU: Video; the second: digital: Off too; the
                                              // computer's own card: Off (Wi-Fi) or Video (digital: where it can). ELRS: by the ELRS tab's Source
  std::string title, detail;
  bool video = false; // the card can carry the digital link
  bool elrs = true;   // ... can listen for ExpressLRS
  bool operator==(const AdapterRow &) const = default;
};

struct LinkRow { // one to pick from: an ExpressLRS link in the ELRS tab, a camera in digital's Channel tab
  int id;
  std::string title, detail; // (a camera's title: short, for its channel's button)
  bool shown; // the one on the picture
  int channel = 0, bars = 0; // a camera's: where the scan heard it, and how well (0 to 4)
  int width = 20;            // ... its channel's, MHz
  bool operator==(const LinkRow &) const = default;
};

// What the menu shows about the radio, as main has it (four times a second)
struct MenuState {
  enum class Tone { Idle, Searching, Locked } tone = Tone::Idle; // the preview's dot
  std::string headline;                // over the preview, beside the dot (not while locked)
  std::string detail;                  // the status line's words
  std::string recording;               // how long it has recorded; "": it does not
  bool scanning = false;
  int scan_step = 0, scan_steps = 0;
  double scan_mhz = 0;      // analog: where it is
  int scan_age = -1;        // the last scan ended so many minutes ago; -1: none has yet, or one runs
  std::vector<Found> found; // the last scan's
  bool can_scan = true;      // (analog: with an adapter on the picture)
  bool ready = false;        // ... and a page may do it by itself (Menu::tick): there was no picture yet from the channel or camera chosen
  std::vector<AdapterRow> adapters; // the Signal tab's
  int gain_max = 63;
  bool elrs_tab = false;      // an adapter can listen for ExpressLRS: the ELRS tab
  std::string sim_note;       // Sim's: its game
  std::string elrs_note;      // ... its words over the links
  std::string phrase_note;    // ... and under the binding phrase
  std::string stick_note;     // ... and under Stick control
  std::string line_note;      // why the stick line is hidden, or for what it is not ("": nothing to say)
  bool arm_heard = false;     // for Record on arm: the picked link says whether the quad is armed
  bool link_waits = false;    // Sim: the binding phrase's link was not heard yet, and the one picked before does not count meanwhile
  int stick_hold = 1;         // seconds the opening is held
  int stick_wait = 0;         // seconds until the sticks count; 0: not waiting
  std::vector<LinkRow> elrs;  // ... the links heard
  // Digital video (Settings::digital: its own Channel, View, Signal and Camera in place of the analog tabs)
  std::string camera, camera_note; // the camera, how it is heard ("": none picked)
  std::string camera_name;         // ... in short
  int camera_bars = 0;             // ... its signal, 0 to 4
  std::vector<LinkRow> cameras;    // those the last scan found
  std::vector<int> busy;           // ... and how busy each of kCameraChannels was, % (-1: no reading)
  std::vector<std::string> tx_ports, tx_names; // the adapters to choose the transmitting one from (as Settings::tx_port), and their names; one: it, no choice; empty: not shown
  std::string tx_port, tx_note;      // ... the one that does; the words under it
  bool sound = false;              // sound comes with the video
  std::string key_note;            // under its key
  bool has_key = false;
  bool commands = false;           // the camera takes commands: its Camera tab
  std::string locked_note;         // ... or why it takes none
  std::string quality, move_note;  // ... its link mode (link_process.h); about its channel, or why it takes none
  int camera_channel = 0, camera_width = 20; // (MHz)
  std::string range_note;                      // ... why its last change to or from 10 MHz failed ("": it did not)
  bool has_10 = false;                         // the adapter can do 10 MHz
  std::map<std::string, std::string> settings; // ... its other settings (link_process.h); empty: it does not say them
  std::string setting_note;                    // ... what becomes of one asked for
  bool operator==(const MenuState &) const = default;
};

struct MenuActions { // (one not set: nothing to do)
  std::function<void()> tune = [] {};      // Settings::channel_mhz changed
  std::function<void()> scan = [] {};      // Update pressed, or by itself (Menu::tick)
  std::function<void()> picture = [] {};   // comb, smooth lines, hold torn or vsync changed
  std::function<void()> gain = [] {};      // gain_auto or gain_db changed
  std::function<void()> fullscreen = [] {}; // the full screen switch
  std::function<void()> quit = [] {};       // EXIT pressed
  std::function<void()> record;             // REC (or STOP) pressed; none: no such button
  std::function<void()> link = [] {};       // Settings::retransmit or tx_qdb changed
  std::function<void()> transmitter = [] {}; // Settings::tx_port picked (perhaps the same again: it was not there before)
  std::function<void()> sound = [] {};      // Settings::sound changed
  std::function<void(int id)> camera = [](int) {}; // one of the cameras picked
  std::function<void(const std::string &)> quality = [](const std::string &) {}; // the camera's link mode picked
  std::function<void(int channel)> move = [](int) {}; // the camera to another channel
  std::function<void(const std::string &, const std::string &)> setting = [](const std::string &, const std::string &) {}; // a setting of the camera's: its name, the value
  std::function<void(const std::string &)> key = [](const std::string &) {}; // the camera's key typed ("": forget it)
  std::function<void()> jobs = [] {};       // Settings::rx2 or mt changed (elrs_link the menu sets by itself: the figures follow)
};

struct Rect {
  float x = 0, y = 0, w = 0, h = 0;
  bool in(float px, float py) const { return px >= x && px < x + w && py >= y && py < y + h; }
};

// A step through the menu without a pointer: the arrow keys and Enter, or a radio's sticks (stick_nav.h)
enum class Nav { Up, Down, Select, Back, Open, Close };

class Menu {
public:
  explicit Menu(Settings &s) : _s(s) {}
  // (the mark on the switch stays there, although REC may come or go before it; on REC: to the tabs)
  void tell(MenuActions a) { if (_focus >= 0 && _focus < _page) _to_switch = _focus == _page - 1, _focus = kOnTabs; release(), _a = std::move(a), _hits.clear(), _items.clear(), _page = _start = 0, _inside = false, _mode = _s.mode(), _chosen = {-1}; } // (what was drawn before: another's)
  bool open = false;
  void show(int tab) { open = true, _tab = tab, _typing = nullptr, _dropped = false; } // open on a tab (0 Channel, 1 View, 2 Picture, 3 Signal, 4 ELRS; digital: 0 Channel, 1 View, 2 Signal, 3 Camera settings, 4 ELRS; Sim: 0 Sim, 1 View)
  bool fullscreen = false; // (the window's, for the switch)
  ScreenModes *screen = nullptr; // the window's, where fpvNOW has the screen to itself: its choice in place of that switch
  // The menu over a w x h window; returns where the preview goes (the window draws the picture there, then over()).
  // now: seconds on a clock that is never set, for what moves
  Rect draw(Painter &p, int w, int h, const MenuState &st, double now);
  void not_drawn() { _s.elrs_page = false, _drawn_tab = -1, _moving = false, _typing = nullptr, _focus = kOnTabs, _to_switch = false, _key.clear(), _inside = _dropped = _stepping = false, _shut_at = 0; } // (closed: it opens anew the next time)
  bool moving() const { return _moving; }                          // the logo in it was still on its way when last drawn: to be drawn again soon
  void over(Painter &p, const MenuState &st); // the dot and headline over the preview
  float preview_radius() const { return dp(13); }
  void record() { if (_a.record) _a.record(); } // (the R key too)
  // Pointer: press, drag (with the button down) and release, in window pixels (press: with the menu open)
  void press(float x, float y);
  void drag(float x);
  bool point(float x, float y); // the pointer is there, no button down (-1, -1: it left): true: over something else now, to be drawn
  void release();
  // One step. On the rail Up and Down go through the tabs (over them Analog and Digital, then REC; under them the
  // preview, where Select closes the menu), Select goes into the page, Back closes the menu. On the page they go through what can be set, Select does it (of two it takes the other
  // one; of more, and on a slider, Up and Down then change it, Select takes it), Back returns. sticks: what is for a hand
  // only is passed over, and a menu they opened closes by itself (idle) after some time without a step. True: taken
  bool nav(Nav n, double now, bool sticks = false);
  bool idle(double now); // true: it closed
  // Often, open or not: a page that shows what is on the air scans by itself once it has waited 5 s for a picture (MenuState::ready): once
  // while the menu is open
  void tick(const MenuState &st, double now);
  // Keys (evdev codes): Esc closes; Tab and Shift+Tab change the tab; the arrows and Enter: nav; typed: what the key types in
  // the keyboard's layout (UTF-8), for a text field while it is being typed in (printable ASCII; Enter or Esc ends that).
  // True: taken.
  // pad: from a gamepad (for the key hints).
  bool key(unsigned code, bool shift, const char *typed, double now, bool pad = false);

private:
  struct Hit {
    Rect r;
    std::function<void(float x, float y)> act;
  };
  void page_channel(Painter &p, Rect c, const MenuState &st);
  void page_link(Painter &p, Rect c, const MenuState &st);
  void page_camera(Painter &p, Rect c, const MenuState &st);
  void page_camera_channel(Painter &p, Rect c, const MenuState &st);
  void page_view(Painter &p, Rect c, const MenuState &st);
  void page_line(Painter &p, Rect c, const MenuState &st);
  void page_picture(Painter &p, Rect c);
  void page_signal(Painter &p, Rect c, const MenuState &st);
  float adapter_rows(Painter &p, Rect c, float y, const MenuState &st); // a line, then each with its figures and its job; returns where they end
  float elrs_source(Painter &p, Rect c, float y, const MenuState &st); // returns its height
  float stick_help(Painter &p, Rect c, float y, int hold); // returns its height
  void page_elrs(Painter &p, Rect c, const MenuState &st);
  void page_sim(Painter &p, Rect c, const MenuState &st);
  float stick_rows(Painter &p, Rect c, float y, const MenuState &st); // Ground OSD and Stick control; returns where they end
  // the controls; each notes its hit
  void hit(Rect r, float radius, std::function<void()> act); // a button: a click or Select
  void ring(Painter &p, Rect r, float radius, bool inside);
  void go(int tab);
  struct Item;
  int pointed(const std::vector<Item> &items) const; // the id of the page's one under the pointer (-1: none, or it has none)
  void focus(Painter &p, const std::vector<Item> &before); // where the steps are, over the page
  void contours(Painter &p, float x0, float w, float h, Rect rail, Rect card); // the lines behind the two
  // What the keys, the buttons or the sticks do now, under the card: only while the steps are by them, and for what was used last
  void hints(Painter &p, float x, float y);
  void segmented(Painter &p, Rect r, const std::vector<std::string> &labels, int selected, std::function<void(int)> pick);
  // The one selected; a click opens the list of all under it (drawn last, over the page: drop_list)
  void dropdown(Painter &p, Rect r, const std::vector<std::string> &labels, int selected, std::function<void(int)> pick);
  void drop_list(Painter &p, float w, float h);
  void toggle(Painter &p, Rect r, bool on, std::function<void(bool)> set);
  // Update and what the scan is doing, from y; the words only where they end before `until`
  void scan_row(Painter &p, Rect c, float y, const MenuState &st, float until);
  // The channel the steps are on, in words at the right end of Update's row (bars: 0: none); returns where it begins
  float says(Painter &p, Rect c, float y, const std::string &name, int mhz, int bars, const std::string &words);
  // What was found, over the columns of a tab's chart: a name each at its x, higher where it would lie on another, with a line down
  // to `floor` (none over `top`). act: a click, or Select, on it (none: it only shows)
  struct Tag {
    float x = 0;
    std::string name;
    int bars = 0;    // (0: none)
    bool on = false; // the one on the picture
    int id = -1;
    std::function<void()> act;
    std::string does;
    float grown = 1; // (grown())
  };
  void tags(Painter &p, Rect c, float top, float floor, float unit, const std::vector<Tag> &tags);
  // The two Channel pages' own: the first row's two lines (the note no wider than w)
  void heading(Painter &p, Rect c, const std::string &title, const std::string &note, float w);
  // A channel's button: white: chosen; filled: someone is there; pointed: the pointer is on it, or the steps on its name in the chart
  void tile(Painter &p, Rect t, bool chosen, bool pointed, bool there);
  void column(Painter &p, float x, float half, float base, int n, Rgba lit, float grown); // four blocks, n of them lit
  void under(Painter &p, float x, float base, const std::string &name, int px, bool lit, bool watched); // a channel's name and mark under the chart
  float grown(int id); // how far what a scan has found has come up since it was first drawn, 0 to 1 (id: any, but not another within 3 of it)
  // Where the scan is, x: it glides there with a trail, half: so much it sees on either side; gone soon after the scan's end
  void light(Painter &p, Rect c, float x, float half, float y, float h);
  void see_first(Painter &p, Rect c, float y, const std::string &title); // where a chart will be
  static constexpr int kTileId = 0x10000; // (+ which one: a channel's button)
  // The rows to pick from, a tile each as far as they fit, the one shown lit
  void link_rows(Painter &p, Rect c, float y, const std::vector<LinkRow> &rows, std::function<void(int id)> pick);
  // A slider with its value in words on its left; t: where it is, 0..1; step: of one Up; returns its height
  float slider(Painter &p, Rect c, float y, const std::string &value, float t, float step, std::function<void(float t)> set);
  // A row with a text field (a click types in it; hint: shown while it is empty) and, where there is something to
  // forget, Forget beside it; returns the row's height
  float text_row(Painter &p, Rect c, float y, const std::string &title, const std::string &detail, std::string &text, const char *hint,
                 std::function<void()> forget);
  float setting_row(Painter &p, Rect c, float y, const std::string &title, const std::string &detail, float control_w, float pad = 9);
  float switch_row(Painter &p, Rect c, float y, const std::string &title, const std::string &detail, bool on, std::function<void(bool)> set, float pad = 9);
  float choice_row(Painter &p, Rect c, float y, const std::string &title, const std::string &detail, float each, const std::vector<std::string> &labels, int selected, std::function<void(int)> pick, float pad = 9);
  void divider(Painter &p, Rect c, float y); // between two rows
  void bars(Painter &p, float right, float bottom, float unit, int n, Rgba lit, Rgba dim);
  float dp(float v) const { return v * _dp; }
  int sp(float v) const { return static_cast<int>(v * _dp + 0.5f); }

  Settings &_s;
  MenuActions _a;
  bool starting() const { return _s.mode() != _mode; }
  int elrs_tab() const { return _s.simulator ? -1 : 4; } // (Sim has none)
  int line_tab() const { return _s.simulator ? 2 : 5; }
  int _tab = 0, _tabs = 4; // (_tabs: as last drawn)
  size_t _rows_from = 0;   // the first of the links shown, when there is no room for all
  std::string *_typing = nullptr; // the text field that takes the keys: the binding phrase's or the key's
  std::string _key;               // the camera's key as it is typed (told of at Enter)
  struct { // the camera's settings as it last said them: they stay, dim, while it takes no commands
    std::string camera, quality;
    std::map<std::string, std::string> settings;
    bool has_10 = false;
  } _was;
  float _dp = 1;
  PropWash _wash;
  bool _moving = false;
  double _now = 0; // draw's
  struct Light {
    bool on = false;            // (the scan runs)
    double since = 0;           // ... or not, since
    float at = -1;              // where it is; -1: not drawn yet
    double drawn = 0;           // ... then
    float lit(double now) const { return on ? 1 : std::max(0.f, 1 - static_cast<float>((now - since) / 0.35)); } // (it goes out)
  } _light;
  std::map<int, double> _born;  // grown()'s: since when each is drawn
  float _px = -1, _py = -1;     // the pointer
  int _mode = 0; // (Settings::mode: whose actions _a are; the settings say another one: that one is about to start)
  int _drawn_tab = -1; // (as last drawn, the digital ones from 10 on, Sim's from 20; -1: not open)
  Rect _preview;
  std::vector<Hit> _hits;
  bool _dropped = false; // the page's drop-down is open
  struct Drop {
    Rect r; // (its button)
    std::vector<std::string> labels;
    int selected;
    std::function<void(int)> pick;
  };
  std::optional<Drop> _drop; // ... as this draw has it
  // What the steps can reach, in its order, as last drawn
  struct Item {
    Rect r;
    float radius;
    int n = 1, selected = 0;       // of so many the one selected (1: a button, 0: a slider)
    std::function<void(int)> pick; // (a slider: so many steps on)
    bool list = false;             // a drop-down
    int id = -1;                   // a link's, a camera's, a signal's found, an adapter's row: they can move
    bool hand = false;             // not by sticks: a text field, what forgets one, whose link it is
    std::string does = {};         // what Select does there, for the key hints; "": nothing to say
  };
  static constexpr int kOnTabs = -1, kOnPreview = -2;
  std::vector<Item> _items;       // REC and the switch over the tabs, then from _page on the page's
  int _page = 0, _start = 0;      // (_start: where one comes in, the one chosen)
  bool _to_switch = false;       // the mark goes to the switch with the next draw
  int _focus = kOnTabs, _at = 0;  // where: an item, on the tabs or on the preview under them; the choice among an item's while inside it
  bool _inside = false;
  bool _stepping = false; // the last input was a step: where they are is shown
  enum class By { Keys, Pad, Sticks } _by = By::Keys; // ... and what it was made with
  int _marked = -1;       // the id of the thing they, or the pointer, are on, as last drawn (-1: none, or it has no id)
  int _looks = -1;        // tick's: the mode the menu is open in (-1: closed), and since when it waits there (kLooked: no more), for what is chosen
  static constexpr double kLooked = 1e300;
  double _waits = 0;
  std::array<int, 4> _chosen{};
  double _shut_at = 0;    // when a menu the sticks opened closes by itself (0: it does not)
  std::function<void(float x)> _dragging; // the slider under the pointer, while it is held
};


} // namespace fpv
