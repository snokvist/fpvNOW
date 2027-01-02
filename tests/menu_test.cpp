// SPDX-License-Identifier: GPL-2.0-only
// The menu by steps (src/menu.h, nav and key), drawn on nothing: what they do, and what changes under them meanwhile.
#include <linux/input-event-codes.h>

#include <cstdio>
#include <cstdlib>
#include <string>

#include "../src/link_process.h"
#include "../src/menu.h"

using namespace fpv;

namespace fpv { // (a painter that only measures)
Painter::Painter() {}
Painter::~Painter() {}
float Painter::text(float x, float, const std::string &s, int px, Rgba, Face f) { return x + width(s, px, f); }
float Painter::width(const std::string &s, int px, Face) { return 0.55f * static_cast<float>(px) * static_cast<float>(s.size()); }
std::vector<std::string> Painter::wrap(const std::string &s, int, float, Face) { return {s}; }
void Painter::rect(float, float, float, float, Rgba, float) {}
void Painter::outline(float, float, float, float, Rgba, float, float) {}
void Painter::line(float, float, float, float, float, Rgba) {}
Painter::Mask Painter::drawing(const std::string &, const char *, int, float) { return {}; }
void Painter::mask(const Mask &, float, float, Rgba, float, const Rounded *) {}
void Painter::draw(int, int) {}
} // namespace fpv

static int g_fail = 0;
#define CHECK(c)                                                 \
  do {                                                           \
    if (!(c)) {                                                  \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);   \
      g_fail++;                                                  \
    }                                                            \
  } while (0)

struct Bench {
  Settings s;
  Menu m{s};
  Painter p;
  MenuState st;
  double t = 100;
  std::string did;
  Bench(bool digital, int tab) {
    s.digital = digital;
    MenuActions a;
    a.tune = [this] { did += "tune " + std::to_string(s.channel_mhz) + ";"; };
    a.scan = [this] { did += "scan;"; };
    a.gain = [] {};
    a.record = [this] { did += "record;"; };
    a.transmitter = [this] { did += "tx " + s.tx_port + ";"; };
    a.move = [this](int ch) { did += "move " + std::to_string(ch) + ";"; };
    a.camera = [this](int id) { did += "camera " + std::to_string(id) + ";"; };
    a.quality = [this](const std::string &q) { did += "quality " + q + ";"; };
    a.key = [this](const std::string &k) { did += "key '" + k + "';"; };
    a.setting = [this](const std::string &k, const std::string &v) { did += k + "=" + v + ";"; };
    m.tell(a);
    m.show(tab);
    draw();
  }
  void draw() { m.open ? static_cast<void>(m.draw(p, 1280, 800, st, t += 0.03)) : m.not_drawn(); }
  // U D S B: a step each, by the keys (or the sticks), a draw after each
  std::string go(const std::string &steps, bool sticks = false) {
    did.clear();
    for (const char c : steps) {
      if (sticks)
        m.nav(c == 'U' ? Nav::Up : c == 'D' ? Nav::Down : c == 'S' ? Nav::Select : Nav::Back, t, true);
      else
        m.key(c == 'U' ? KEY_UP : c == 'D' ? KEY_DOWN : c == 'S' ? KEY_RIGHT : KEY_LEFT, false, "", t);
      draw();
    }
    return did;
  }
};

int main() {
  char dir[] = "/tmp/fpvnow-menu-test-XXXXXX";
  if (!mkdtemp(dir))
    return 1;
  setenv("XDG_CONFIG_HOME", dir, 1);
  { // in at the channel chosen; Update stays marked while it scans, and a second Select does nothing
    Bench b(false, 0);
    CHECK(b.go("SDDDS") == "tune 5732;"); // (none chosen: from the bands on; R1, R2, R3 behind them)
    b.go("DDDDD");
    CHECK(b.go("DS") == "scan;");
    b.st.scanning = true, b.draw();
    CHECK(b.go("S").empty());
    b.st.found = {{5806, 30}}, b.draw();
    CHECK(b.go("DS") == "tune 5806;" && b.go("US").empty()); // (one it found is watched at once)
    b.st.scanning = false, b.draw();
    CHECK(b.go("S") == "scan;");
    CHECK(b.go("DS") == "tune 5806;");
    CHECK(b.go("BSDS") == "tune 5843;"); // (in at R5)
    b.go("B");
    CHECK(b.go("UUS") == "record;");
    CHECK(b.m.open);
    CHECK(b.go("BB").empty() && !b.m.open);
  }
  { // the screen's size and rate, on a board: a list in the full screen switch's place, then Keep there
    Bench b(false, 1);
    int kept = 0;
    ScreenModes screen({}, [] { return std::vector<ScreenMode>{{1920, 1080, 60, true}, {1920, 1080, 50}, {1280, 720, 60}}; }, [&](const ScreenMode &m) { return b.did += "set " + m.name() + ";", true; }, [&](const ScreenMode &) { kept++; });
    screen.begin();
    b.m.screen = &screen;
    b.draw();
    CHECK(b.go("SDDDDDDSDDS") == "set 1920x1080, 50 Hz;" && screen.trial() && kept == 0);
    CHECK(b.go("S").empty() && !screen.trial() && kept == 1 && b.s.screen_w == 0); // (saving it is the window's)
    CHECK(b.go("SUUS") == "set Auto;" && b.go("B").empty() && screen.trial());
  }
  { // the camera's channel: in at its own, where Select does nothing; after a move the mark is still on the one taken
    Bench b(true, 0);
    b.st.commands = true, b.st.camera_channel = 60, b.draw();
    CHECK(b.go("SSS").empty());
    CHECK(b.go("DSUS").empty());           // (not scanned: it may not be free)
    b.st.scan_age = 0, b.draw();
    CHECK(b.go("DS") == "move 64;");
    const auto first = [&](const char *note) { // where the first button begins: whatever is said over it
      b.st.move_note = note, b.did.clear(), b.draw();
      for (float y = 60; y < 400; y++)
        if (b.m.press(640, y), b.m.release(), !b.did.empty())
          return y;
      return 0.f;
    };
    CHECK(first("Short") > 0 && first("Short") == first("Press a camera to watch it, or a free channel to move yours there. If the link does not hold, it comes back after 10 s. Do it on the ground"));
    b.st.camera_channel = 64, b.draw();
    CHECK(b.go("S").empty());
  }
  { // a channel with a camera on it: that one is watched; a free one: the camera goes there, where it takes commands
    Bench b(true, 0);
    b.s.camera_id = 7, b.st.camera = "x", b.st.camera_name = "0007", b.st.camera_channel = 36, b.st.camera_bars = 4, b.st.commands = true, b.st.scan_age = 0;
    b.st.cameras = {{7, "0007", "", false, 44, 3}, {8, "0008", "", false, 40, 2}, {9, "0009", "", false, 40, 3}}, b.draw();
    CHECK(b.go("SS").empty());             // (its own)
    CHECK(b.go("DS") == "camera 9;");      // (of two the stronger)
    CHECK(b.go("DS") == "camera 7;");      // (its own, where the scan saw it)
    b.st.camera_bars = 0, b.draw();        // (a fade changes no button)
    CHECK(b.go("S") == "camera 7;");
    b.st.camera_bars = 4;
    b.st.commands = false, b.draw();
    CHECK(b.go("DS").empty() && b.go("US") == "camera 7;" && b.go("US") == "camera 9;"); // (nothing moves; watching needs no commands)
    b.st.scanning = b.st.commands = true, b.st.scan_age = -1, b.draw(); // (what a scan has found is watched at once; nothing is moved meanwhile)
    CHECK(b.go("S") == "camera 9;" && b.go("US").empty() && b.go("DDDS").empty());
    Bench n(true, 0); // no camera picked: in at Update, and what was found is next
    CHECK(n.go("SS") == "scan;");
    n.st.cameras = {{8, "0008", "", false, 40, 2}, {9, "0009", "", false, 40, 3}}, n.draw();
    CHECK(n.go("DS") == "camera 8;" && n.go("DS") == "camera 9;"); // (each of two on a channel)
    n.st.camera = "x", n.st.camera_name = "0009", n.st.camera_channel = 40, n.st.camera_bars = 3, n.st.cameras[1].shown = true, n.draw();
    CHECK(n.go("S").empty() && n.go("BSS").empty()); // (the one watched)
    n.go(std::string(24, 'D'));
    CHECK(n.go("S") == "scan;" && n.go("DS") == "camera 8;"); // (the other, on the same channel)
  }
  { // a page with Update scans by itself 5 s after it was opened or something was chosen, once while the menu is open; not where there
    // was a picture (ready), not on another page
    const auto wait = [](Bench &b, double s) {
      b.did.clear();
      for (int k = 0; k < s * 10; k++)
        b.m.tick(b.st, b.t += 0.1);
      return b.did;
    };
    for (const bool digital : {false, true}) {
      Bench b(digital, 0);
      CHECK(wait(b, 9).empty());
      b.st.ready = true;
      CHECK(wait(b, 4.5).empty());
      (digital ? b.s.camera_channel : b.s.channel_mhz)++;
      CHECK(wait(b, 4.5).empty() && wait(b, 1) == "scan;" && wait(b, 9).empty());
      b.m.show(1), wait(b, 6), b.m.show(0);
      CHECK(wait(b, 9).empty());
      b.m.open = false, wait(b, 1), b.m.open = true, b.m.show(1);
      CHECK(wait(b, 9).empty());
      b.m.show(0);
      CHECK(wait(b, 4.5).empty() && wait(b, 1) == "scan;"); // (not while it is only passed by)
    }
    Bench b(true, 0); // switched to analog, whose adapter takes a while to open: the 5 s begin there, also where digital was still scanning
    b.st.ready = true, wait(b, 3), b.st.scanning = true, wait(b, 1), b.s.digital = false, wait(b, 1), b.t += 4, b.st.scanning = false;
    MenuActions now;
    now.scan = [&b] { b.did += "scan;"; };
    b.m.tell(now);
    CHECK(wait(b, 4.5).empty() && wait(b, 1) == "scan;");
  }
  { // the pointer: something else under it is told once; not while the steps are in use, and not once it left
    Bench b(true, 0);
    b.st.camera_channel = 60, b.st.camera_name = "0007", b.draw();
    const float x = 380, y = 190; // (channel 36)
    CHECK(b.m.point(x, y) && !b.m.point(x + 2, y) && b.m.point(x + 95, y) && b.m.point(-1, -1) && !b.m.point(-1, -1));
    b.go("S");
    CHECK(!b.m.point(x, y) && !b.m.point(x + 2, y)); // (the steps are in use: not for a touch of the table)
    CHECK(b.m.point(x + 95, y) && !b.m.point(x + 97, y)); // moved: the pointer's again
    b.m.open = false;
    CHECK(!b.m.point(x + 95, y));
  }
  { // the scan's light and what comes up in it are drawn again and again; soon after the scan nothing moves
    for (const bool digital : {false, true}) {
      Bench b(digital, 0);
      const auto rests = [&](double s) {
        for (int k = 0; k < s * 30; k++)
          b.draw();
        return !b.m.moving();
      };
      CHECK(rests(2));
      b.st.scanning = true, b.st.scan_steps = 25;
      for (int k = 1; k < 20; k++) {
        b.st.scan_step = k, b.st.scan_mhz = 5645 + 15 * k, b.st.busy.assign(25, -1), std::fill_n(b.st.busy.begin(), k, 30);
        if (k > 9)
          b.st.found = {{5732, 30}}, b.st.cameras = {{9, "0009", "", false, 44, 3}};
        CHECK(!rests(0.2));
      }
      b.st.scanning = false, b.st.scan_age = 0;
      CHECK(!rests(0.1) && rests(0.6));
      b.st.found.push_back({5800, 30}), b.draw(); // (without a scan: at once)
      CHECK(!b.m.moving());
      b.st.scanning = true, b.draw(); // the other mode chosen while it scans: its page shows nothing of this one's scan
      CHECK(!rests(1));
      b.s.digital = !digital;
      CHECK(rests(2));
    }
  }
  { // one found is watched by a click on its name, on its column too; names over each other: each its own
    Bench b(false, 0);
    b.s.band = 'F', b.st.scan_age = 0, b.st.found = {{5740, 30}, {5760, 30}, {5780, 30}, {5800, 30}}, b.draw();
    for (const int want : {5740, 5760, 5780, 5800}) {
      const float x = 360 + static_cast<float>(want - 5350) / 620 * 868.6f;
      b.did.clear(), b.m.press(x, 640), b.m.release(), b.draw();
      CHECK(b.did == "tune " + std::to_string(want) + ";");
      bool named = false;
      for (float y = 480; y < 575 && !named; y += 4)
        b.did.clear(), b.m.press(x, y), b.m.release(), b.draw(), named = b.did == "tune " + std::to_string(want) + ";";
      CHECK(named);
    }
  }
  { // the choices change while one is marked: none is taken
    Bench b(true, 3);
    b.st.commands = true, b.st.quality = "8000";
    b.st.settings = {{"txpwr_auto", "0"}, {"txpwr_qdb", "-48"}, {"fec", "auto"}, {"card", "1"}, {"rec", "0"}, {"rec_boot", "0"}};
    b.draw();
    CHECK(b.go("SDDSDDS") == "txpwr_qdb=-12;");
    CHECK(b.go("SDD").empty());
    b.st.settings.erase("txpwr_auto"), b.draw();
    CHECK(b.go("S").empty());
  }
  { // the link modes by the channel's width, in two rows; with an adapter without 10 MHz that row is there too, and does nothing
    Bench b(true, 3);
    b.st.commands = b.st.has_10 = true, b.st.quality = "4000", b.st.settings = {{"fec", "auto"}};
    b.draw();
    CHECK(b.go("SDS") == "quality 1500;");
    b.st.quality = "1500", b.draw();
    CHECK(b.go("S").empty() && b.go("USDS") == "quality auto60;"); // (the one it has; back to 20 MHz)
    Bench w(true, 3);
    w.st.commands = true, w.st.quality = "4000", w.st.settings = {{"fec", "auto"}};
    w.draw();
    CHECK(w.go("SDS").empty() && w.go("USUS") == "quality auto60;");
  }
  { // the camera takes no commands for a while: its settings stay where they are, and neither a click nor a step does anything
    const auto clicks = [](Bench &b) { // what clicks all over the page do, but for the key's
      b.did.clear();
      for (float y = 80; y < 800; y += 8)
        for (float x = 340; x < 1250; x += 20)
          if (b.m.press(x, y), b.m.release(), b.did.rfind("key", 0) == 0)
            b.did.clear();
      return b.did;
    };
    Bench b(true, 3);
    b.st.camera_name = "0007", b.st.has_10 = b.st.commands = true, b.st.quality = "auto", b.st.locked_note = "Changing";
    b.st.settings = {{"txpwr_auto", "1"}, {"txpwr_qdb", "-48"}, {"fec", "auto"}, {"card", "1"}, {"rec", "0"}, {"rec_boot", "0"}};
    b.draw();
    CHECK(clicks(b).find("quality 1500") != std::string::npos && b.did.find("fec=on") != std::string::npos);
    CHECK(b.go("SDS") == "quality 1500;");
    b.st.commands = false, b.st.quality.clear(), b.st.settings.clear(), b.draw();
    CHECK(b.go("SS").empty() && clicks(b).empty());
    b.st.commands = true, b.st.quality = "1500", b.draw(); // (its settings come a moment later)
    CHECK(clicks(b).find("quality auto") != std::string::npos && b.did.find("fec") == std::string::npos);
    b.st.settings = {{"fec", "auto"}}, b.draw();
    CHECK(clicks(b).find("fec=on") != std::string::npos);
    b.st.commands = false, b.st.camera_name = "0008", b.draw(); // (another camera's are not shown for it)
    CHECK(clicks(b).empty());
    const auto key_at = [](Bench &b) { // how far down the key's row is: under the settings, where there are any
      for (int y = 80; y < 800; y += 8)
        for (int x = 340; x < 1250; x += 20)
          if (b.did.clear(), b.m.press(static_cast<float>(x), static_cast<float>(y)), b.m.release(), b.did.rfind("key", 0) == 0)
            return y;
      return 0;
    };
    Bench other(true, 3), none(true, 3); // (nor when that one takes commands and has said none itself)
    for (Bench *o : {&other, &none})
      o->st.has_key = o->st.commands = true, o->st.quality = "auto", o->st.camera_name = "0007";
    other.st.settings = {{"fec", "auto"}, {"rec_boot", "0"}}, other.draw(), none.draw();
    const int with = key_at(other);
    other.st.settings.clear(), other.draw();
    CHECK(key_at(other) == with); // (its own stay)
    other.st.camera_name = "0008", other.draw();
    CHECK(key_at(none) > 0 && with > key_at(none) && key_at(other) == key_at(none));
  }
  { // the one chosen is heard by the scan on its channel at the other width: its button watches it there; not while it is heard where it is
    Bench b(true, 0);
    b.s.camera_id = 7, b.st.camera = "x", b.st.camera_name = "0007", b.st.camera_channel = 60, b.st.camera_width = 20, b.st.scan_age = 0;
    b.st.cameras = {{7, "0007", "", false, 60, 3, 10}}, b.draw();
    CHECK(b.go("SS") == "camera 7;");
    b.st.camera_bars = 3, b.draw();
    CHECK(b.go("S").empty());
  }
  { // the link drops: what is left there is the key, and the next Select does not forget it
    Bench b(true, 3);
    b.st.has_key = b.st.commands = true, b.st.quality = "8000";
    b.st.settings = {{"txpwr_auto", "0"}, {"txpwr_qdb", "-48"}, {"fec", "auto"}, {"card", "1"}, {"rec", "0"}, {"rec_boot", "0"}};
    for (const char *to : {"S", "SD", "SDD", "SDDD"}) {
      b.st.commands = true, b.draw(), b.go(std::string("BB").substr(1) + to);
      b.m.open = true;
      b.st.commands = false, b.draw();
      CHECK(b.go("S").empty());
    }
  }
  { // rows that change places: the mark goes with its own, and to the tabs when that is gone
    Bench b(true, 0);
    b.st.cameras = {{1, "A", "", false, 40, 3}, {2, "B", "", false, 44, 3}}, b.draw();
    b.go("SDD");
    b.st.cameras = {{3, "C", "", false, 36, 3}, {1, "A", "", false, 40, 3}, {2, "B", "", false, 44, 3}}, b.draw();
    CHECK(b.go("S") == "camera 2;");
    b.st.cameras = {{3, "C", "", false, 36, 3}, {1, "A", "", false, 40, 3}, {4, "D", "", false, 44, 3}}, b.draw();
    CHECK(b.go("S").empty());
  }
  { // a scan finds one more between those there: the mark stays on its own
    Bench b(false, 0);
    b.st.found = {{5658, 30}, {5800, 30}}, b.draw();
    b.go("SDDDDDDDDDDDDDDDDDDDD");
    b.st.found = {{5658, 30}, {5740, 30}, {5800, 30}}, b.draw();
    CHECK(b.go("S") == "tune 5800;");
  }
  { // an adapter goes while the mark is on its job, and the card's row takes its place: nothing is chosen
    Bench b(true, 2);
    b.st.adapters = {{AdapterRow::Kind::Second, "Second adapter", "x"}, {AdapterRow::Kind::Card, "Card", "x", true}}, b.draw();
    b.go("SDDDDDDDDU");
    b.st.adapters.erase(b.st.adapters.begin()), b.draw();
    b.go("S");
    CHECK(b.s.card == Job::Off && b.s.rx2 == Job::Picture);
  }
  { // where ExpressLRS comes from: one at a time, and only what is there
    Bench b(false, 4);
    b.st.elrs_tab = true, b.st.adapters = {{AdapterRow::Kind::First, "a", ""}, {AdapterRow::Kind::Card, "Card", ""}}, b.m.show(4), b.draw();
    b.go("SSDS"); // (Off, the card, UART: that always)
    CHECK(b.s.card == Job::Elrs && !b.s.uart);
    b.st.adapters.insert(b.st.adapters.begin() + 1, {AdapterRow::Kind::Second, "b", ""}), b.draw();
    b.go("SSDS"); // (another source came: the mark went back to the tabs)
    CHECK(b.s.rx2 == Job::Elrs && b.s.card == Job::Off && !b.s.uart);
    b.go("SDS");
    CHECK(b.s.uart && b.s.rx2 == Job::Picture && b.s.card == Job::Off && Settings::load().uart);
    b.go("DDS"); // its sticks: with no link to pick
    CHECK(b.s.stick_link == 0);
    b.go("UUSUS");
    CHECK(!b.s.uart && b.s.rx2 == Job::Elrs && b.s.stick_link == -1); // (not another's after that)
    b.s.stick_link = 1234, b.draw();
    b.go("SDS");
    CHECK(b.s.uart && b.s.stick_link == -1); // (nor a link's the receiver's)
    b.s.stick_link = 1234, b.s.save();
    CHECK(Settings::load().stick_link == -1);
    b.s.stick_link = 0, b.s.save();
    CHECK(Settings::load().stick_link == 0);
    b.s.uart = false, b.s.save();
    CHECK(Settings::load().stick_link == -1);
  }
  { // one for ExpressLRS only: it is a source, and the second one stays on the picture
    Bench b(false, 4);
    b.st.elrs_tab = true, b.st.adapters = {{AdapterRow::Kind::First, "a", ""}, {AdapterRow::Kind::Elrs, "RTL8812CU", ""}}, b.m.show(4), b.draw();
    b.go("SSDS");
    CHECK(b.s.rx2 == Job::Elrs && b.s.card == Job::Off);
  }
  { // sources go while the mark is on them: the next step chooses nothing
    Bench b(false, 4);
    b.st.elrs_tab = true, b.st.adapters = {{AdapterRow::Kind::Second, "b", ""}, {AdapterRow::Kind::Card, "Card", ""}}, b.m.show(4), b.draw();
    b.go("SSD");
    b.st.adapters.erase(b.st.adapters.begin()), b.draw();
    b.go("SSDS"); // (into the page, and only then the next)
    CHECK(b.s.card == Job::Elrs);
    Bench c(false, 4);
    c.st.elrs_tab = true, c.st.adapters = b.st.adapters, c.m.show(4), c.draw();
    c.go("SSD");
    c.st.adapters.clear(), c.draw();
    c.go("S");
    CHECK(c.s.card == Job::Off && !c.s.uart);
  }
  { // the card that carries the digital link is not offered
    Bench b(true, 4);
    b.st.elrs_tab = true, b.st.adapters = {{AdapterRow::Kind::Card, "Card", "", true}}, b.s.card = Job::Picture, b.m.show(4), b.draw();
    b.go("SS");
    CHECK(b.s.card == Job::Picture);
    b.st.tx_ports = {"1", kCardPlace}, b.st.tx_names = {"a", "b"}, b.st.tx_port = kCardPlace, b.draw(); // (one on USB, but this still does)
    b.go("SS");
    CHECK(b.s.card == Job::Picture);
    b.st.tx_port = "1", b.s.uart = false, b.draw(); // (the one on USB does)
    b.go("SSDS");
    CHECK(b.s.card == Job::Elrs);
  }
  { // ... in a drop-down too
    Bench b(true, 2);
    b.st.tx_ports = {"1", "2", "3"}, b.st.tx_names = {"a", "b", "c"}, b.st.tx_port = "1", b.draw();
    CHECK(b.go("SDDSDS") == "tx 2;");
    CHECK(b.go("SDD").empty());
    b.st.tx_ports.pop_back(), b.st.tx_names.pop_back(), b.draw();
    CHECK(b.go("S").empty());
  }
  { // a slider keeps what it was set to, however it is left
    Bench b(false, 3);
    b.s.gain_auto = false, b.s.gain_db = 30, b.draw();
    b.go("SDSUU");
    CHECK(b.s.gain_db == 32 && Settings::load().gain_db == 32);
  }
  { // the sticks do not get to what is for a hand: the camera's key, the binding phrase, whose link it is
    Bench b(true, 3);
    b.st.has_key = true, b.draw();
    CHECK(b.go("SS", true).empty());
    CHECK(b.go("SDS") == "key '';"); // (the keys do)
    Bench e(false, 4);
    e.s.phrase = "abc", e.s.elrs_link = e.s.stick_link = 7, e.st.elrs_tab = true, e.st.elrs = {{7, "mine", "", true}, {8, "another", "", false}};
    e.m.show(4), e.draw();
    CHECK(e.s.elrs_page); // (the others are listened to all of the time while the list is on the screen)
    e.m.show(3), e.draw();
    CHECK(!e.s.elrs_page);
    e.m.show(4), e.draw(), e.m.not_drawn();
    CHECK(!e.s.elrs_page);
    e.m.show(4), e.draw();
    e.go("SDDDDDSU", true);
    CHECK(e.s.phrase == "abc" && e.s.elrs_link == 7);
    CHECK(e.s.stick_link == -1); // (the last they get to: their own switch)
    e.go("SDDDDDS");
    CHECK(e.s.elrs_link == 8 && e.s.phrase_over == e.s.phrase_edits);
  }
  { // the switch takes the link shown then; another shown later does not take over. With none: it stays off
    Bench b(false, 4);
    b.st.elrs_tab = true, b.st.elrs = {{7, "mine", "", true}, {8, "another", "", false}};
    b.m.show(4), b.draw();
    b.go("SDDS");
    CHECK(b.s.stick_link == -1);
    b.s.elrs_link = 7, b.st.link_waits = true, b.draw(), b.go("S");
    CHECK(b.s.stick_link == -1); // (it waits for the binding phrase's)
    b.st.link_waits = false, b.draw(), b.go("S");
    b.s.elrs_link = 8, b.draw();
    CHECK(b.s.stick_link == 7 && Settings::load().stick_link == 7);
  }
  { // steps before the next draw: not on the page that was left
    Bench b(false, 1);
    const bool wide = b.s.wide;
    for (const unsigned k : {KEY_DOWN, KEY_RIGHT, KEY_RIGHT})
      b.m.key(k, false, "", b.t);
    CHECK(b.s.wide == wide);
  }
  { // ... nor on what another run had drawn (a change of mode)
    Bench b(false, 0);
    b.m.tell({});
    for (const unsigned k : {KEY_DOWN, KEY_UP, KEY_UP, KEY_RIGHT, KEY_RIGHT})
      b.m.key(k, false, "", b.t);
    b.draw();
    CHECK(b.m.open);
  }
  { // under the last tab the preview: Select there closes the menu
    Bench b(false, 3);
    CHECK(b.go("DDU").empty() && b.m.open);
    CHECK(b.go("DB").empty() && b.m.open);
    CHECK(b.go("DS").empty() && !b.m.open);
  }
  { // a text field: a gamepad's Back leaves it, and only then the page; the arrows do nothing there
    Bench b(false, 4);
    b.st.elrs_tab = true, b.m.show(4), b.draw();
    const auto key = [&](unsigned k, const char *typed = "") {
      const bool taken = b.m.key(k, false, typed, b.t);
      return b.draw(), taken;
    };
    b.go("SDDDS");
    CHECK(key(KEY_X, "x") && key(KEY_LEFT) && key(KEY_UP) && key(KEY_Q, "q") && b.s.phrase == "xq");
    CHECK(b.s.phrase_edits == 2);
    CHECK(key(KEY_BACK) && !key(KEY_X, "x") && b.s.phrase == "xq" && b.m.open);
    CHECK(key(KEY_BACK) && b.m.open && key(KEY_BACK) && !b.m.open && !key(KEY_BACK));
  }
  { // the mark on the switch: still there when REC comes with a source (the next Select does not record), or goes; on REC: to the tabs
    for (const bool rec : {true, false}) {
      Bench b(false, 0);
      MenuActions with, without;
      with.record = [&b] { b.did += "record;"; };
      b.m.tell(rec ? without : with), b.draw();
      b.go("U"); // (the switch: the rail's last)
      b.m.tell(rec ? with : without), b.draw();
      const bool was = b.s.digital;
      CHECK(b.go("S").empty() && b.m.open);
      b.go(was ? "U" : "D");
      CHECK(b.did.find("record") == std::string::npos);
    }
    Bench b(false, 0);
    CHECK(b.go("UUS") == "record;");
    b.m.tell({}), b.draw();
    CHECK(b.go("U").empty() && b.m.open);
  }
  for (const int code : {KEY_TAB, KEY_DOWN}) { // ... a key before that draw: from where it takes the mark, Select does not switch back
    Bench b(false, 0);
    b.go("USDS");
    const bool is = b.s.digital;
    b.m.tell({});
    b.m.key(code, false, "", b.t), b.draw();
    b.go("S");
    CHECK(b.s.digital == is);
  }
  { // the switch goes on to the simulator and back; it has two tabs of its own
    Bench b(false, 0);
    b.st.elrs_tab = true, b.s.channel_mhz = 5658, b.draw();
    b.go("U");
    b.go("SDDS"); // (of three: in, two on, take it)
    CHECK(b.s.mode() == 2 && b.s.channel_mhz == 5806);
    MenuActions a;
    a.tune = a.scan = a.gain = a.jobs = a.sound = [&b] { b.did += "radio;"; };
    b.m.tell(a), b.m.show(0), b.m.not_drawn(), b.draw();
    b.go("SDS");
    CHECK(!b.s.ground_osd && b.did.empty()); // (the page's second, after Radio: Ground OSD)
    b.go("DS");
    CHECK(b.s.stick_link == 0);
    const bool moves = b.s.hud_moves;
    b.m.show(1), b.m.not_drawn(), b.draw(), b.go("SDDS"); // (Figures, Figure style, HUD moves)
    CHECK(b.s.hud_moves != moves && b.did.empty() && b.s.uart && b.s.mode() == 2);
    b.go("DS");
    CHECK(!b.s.rec_on_arm); // (no Record on arm in Sim: after HUD moves comes Full screen)
    b.m.show(2), b.m.not_drawn(), b.draw(), b.go("SS"); // (Stick line, and what comes with it: its camera, its rates, its hover throttle)
    CHECK(b.s.line);
    b.go("DSUUBDSDBDSUB");
    const Settings kept = Settings::load();
    CHECK(b.s.line_tilt == 27 && b.s.line_rate == 660 && b.s.line_hover == 31 && !kept.line && kept.line_tilt == 25); // (the real quad's are its own)
    b.s.set_mode(0), b.s.set_mode(2);
    CHECK(b.s.line && b.s.line_tilt == 27 && b.s.line_rate == 660 && b.s.line_hover == 31);
    // Radio: an adapter on USB in place of the receiver; the real one's jobs stay
    b.st.adapters = {{AdapterRow::Kind::Elrs, "", ""}};
    b.m.show(0), b.m.not_drawn(), b.draw(), b.go("SSUS"); // (Off, USB, UART: one back)
    CHECK(!b.s.uart && b.s.rx2 == Job::Elrs && b.s.stick_link == -1 && b.did == "radio;" && b.s.mode() == 2);
    // ... the computer's own card: it stays the one that transmits in digital
    b.st.adapters = {{AdapterRow::Kind::Card, "", ""}}, b.s.tx_port = kCardPlace;
    b.m.show(0), b.m.not_drawn(), b.draw(), b.go("SSUS");
    CHECK(b.s.card == Job::Elrs && b.s.tx_port == kCardPlace);
    // the binding phrase is on this page here: a letter is its, not a shortcut
    int typed = 0;
    for (float y = 40; y < 780; y += 8) {
      b.m.press(1100, y);
      typed += b.m.key(KEY_Q, false, "q", b.t);
      b.draw();
    }
    CHECK(typed > 0 && b.s.phrase == std::string(static_cast<size_t>(typed), 'q'));
    // two radios on the air, and the sticks move the menu: both are there to be clicked
    b.s.phrase.clear(), b.s.stick_link = 7, b.st.elrs = {{7, "a", "", true}, {8, "b", "", false}}, b.draw();
    for (const int want : {8, 7}) {
      for (float y = 40; y < 780 && b.s.elrs_link != want; y += 8)
        b.m.press(700, y), b.draw();
      CHECK(b.s.elrs_link == want);
    }
    // ... in a low window too, where there is no room for one
    for (const int h : {800, 560, 420, 390, 360}) // (the menu shrinks with it, down to 448)
      for (const int want : {8, 7}) {
        const auto low = [&] { b.m.draw(b.p, 1280, h, b.st, b.t += 0.03); };
        low();
        for (int round = 0; round < 3 && b.s.elrs_link != want; round++)
          for (float y = static_cast<float>(h) + 60; y > 200 && b.s.elrs_link != want; y -= 12)
            b.m.press(700, y), low();
        CHECK(b.s.elrs_link == want);
      }
    // ... and with nobody on the air
    for (int h = 200; h <= 400; h += 20)
      b.st.elrs = std::vector<LinkRow>(), b.m.draw(b.p, 1280, h, b.st, b.t += 0.03);
    // more of them than there is room for: a click on how many more leads to the others, and round to the first
    b.st.elrs.clear();
    for (int i = 1; i <= 9; i++)
      b.st.elrs.push_back({i, "x", "", false});
    b.draw();
    for (const int want : {9, 1}) {
      for (int round = 0; round < 12 && b.s.elrs_link != want; round++)
        for (float y = 790; y > 300 && b.s.elrs_link != want; y -= 25) // (from below: first on how many more, which is about as high)
          b.m.press(700, y), b.draw();
      CHECK(b.s.elrs_link == want);
    }
    b.s.set_mode(0), b.draw();
    CHECK(b.s.channel_mhz == 5658 && !b.s.uart && b.s.rx2 == Job::Picture);
  }
  { // opened by the sticks it closes by itself, by a hand it does not; a key makes it the hand's
    Bench b(false, 0);
    CHECK(!b.m.idle(b.t + 1000));
    b.m.open = false, b.draw();
    CHECK(b.m.nav(Nav::Open, b.t, true) && !b.m.nav(Nav::Open, b.t, true));
    b.draw(), b.go("D", true);
    CHECK(!b.m.idle(b.t + 14) && b.m.idle(b.t + 16) && !b.m.open);
    b.draw(), b.m.nav(Nav::Open, b.t, true), b.draw(), b.go("D");
    CHECK(!b.m.idle(b.t + 1000));
    CHECK(b.m.nav(Nav::Close, b.t, true) && !b.m.open && !b.m.nav(Nav::Down, b.t, true));
  }
  if (std::system(("rm -r " + std::string(dir)).c_str()) != 0)
    return 1;
  return g_fail ? 1 : 0;
}
