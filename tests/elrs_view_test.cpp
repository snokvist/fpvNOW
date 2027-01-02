// SPDX-License-Identifier: GPL-2.0-only
// The sticks heard over the air, over a switch between Analog and Digital (src/elrs_view.h): each has an ElrsView of its own,
// what the sticks were last known to do is kept between them. So a quad armed meanwhile closes the menu. And a receiver on a
// serial port, whose sticks are on another clock.
#include <fcntl.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <optional>
#include <string>
#include <vector>

#include "../src/decode.h"
#include "../src/elrs_view.h"

namespace {
double g_now = 1000, g_boot = -960; // (the clock that is never set: as far behind the system clock)
int g_fail = 0;
} // namespace
namespace fpv {
double now_s() { return g_now; }
const char *raise_priority() { return ""; }
double steady_s() { return g_now + g_boot; }
double boot_s() { return g_now + g_boot; }
} // namespace fpv

#define CHECK(c)                                                 \
  do {                                                           \
    if (!(c)) {                                                  \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);   \
      g_fail++;                                                  \
    }                                                            \
  } while (0)

namespace {

constexpr int kSeed = 0x1234;

// The view shown for `seconds`, 40 times a second, with the link's stick packets or none: how often the menu was to close, and
// all its other steps
struct Steps {
  int closes = 0, others = 0;
};
Steps show(fpv::ElrsView &v, fpv::Settings &s, double seconds, std::optional<bool> armed, uint16_t seed = kSeed) {
  Steps n;
  for (const double end = g_now + seconds; g_now < end; g_now += 0.025) {
    if (armed) {
      studio::elrs::Packet p{};
      p.t = p.t_utc = g_now, p.rate_hz = 250, p.seed = seed, p.type = studio::elrs::kSticks, p.ota = 3;
      p.bytes[6] = *armed ? 0x80 : 0;
      v.links.add({p}, g_now, 80);
    }
    fpv::Overlay o;
    v.show(o, s, armed ? "Listening." : "");
    if (o.nav)
      (*o.nav == fpv::Nav::Close ? n.closes : n.others)++;
  }
  return n;
}

} // namespace

int main() {
  char dir[] = "/tmp/fpvnow-view-test-XXXXXX"; // (what is picked is saved)
  if (!mkdtemp(dir))
    return 1;
  setenv("XDG_CONFIG_HOME", dir, 1);
  fpv::UartSticks uart([] { return std::vector<std::string>{}; }, false);
  fpv::Settings s;
  s.stick_link = kSeed;
  for (const bool kept : {true, false}) {
    fpv::Air air;
    {
      fpv::ElrsView before(uart, air);
      const Steps n = show(before, s, 2, false);
      CHECK(n.closes == 0 && n.others == 0);
    }
    g_now += 3; // (the adapters open)
    if (!kept)
      air = {};
    fpv::ElrsView after(uart, air);
    show(after, s, 1, {}); // (nothing heard yet)
    const Steps n = show(after, s, 3, true);
    CHECK(n.closes == (kept ? 1 : 0) && n.others == 0); // (once; and not where nobody knows that it was disarmed: a menu opened over an armed quad stays)
  }
  { // still disarmed after the switch: nothing happens by itself, and arming then closes it as ever
    fpv::Air air;
    std::optional<fpv::ElrsView> v(std::in_place, uart, air);
    show(*v, s, 2, false);
    v.emplace(uart, air), g_now += 3;
    Steps n = show(*v, s, 1, {});
    CHECK(n.closes == 0 && n.others == 0);
    n = show(*v, s, 2, false);
    CHECK(n.closes == 0 && n.others == 0);
    CHECK(show(*v, s, 1, true).closes == 1);
  }
  { // how long it flies: from its arming, on while the link is lost, and once it is down how long it was; armed when first heard: not known
    fpv::Air air;
    fpv::ElrsView v(uart, air);
    s.hud = s.ground_osd = true;
    const auto panel = [&](double seconds, std::optional<bool> armed) {
      show(v, s, seconds, armed);
      fpv::Overlay o;
      v.show(o, s, "Listening.");
      return o.quad;
    };
    CHECK(panel(2, true).time.empty());
    CHECK(panel(2, false).time.empty());
    fpv::HudPanel q = panel(65, true);
    CHECK(q.head.text == "ARMED" && (q.time == "1:04" || q.time == "1:05"));
    s.elrs_link = kSeed, g_now += 8, v.links.add({}, g_now, 80);
    fpv::Overlay o;
    v.show(o, s, "Listening.");
    CHECK(o.quad.head.text == "ELRS LOST" && (o.quad.time == "1:12" || o.quad.time == "1:13"));
    q = panel(2, true);
    CHECK(q.head.text == "ARMED" && (q.time == "1:14" || q.time == "1:15"));
    q = panel(30, false);
    CHECK(q.head.text == "DISARMED" && (q.time == "\xc2\xb7 FLIGHT 1:14" || q.time == "\xc2\xb7 FLIGHT 1:15"));
    q = panel(5, true);
    CHECK(q.time == "0:04" || q.time == "0:05");
    // another pilot's link shown for a while, and a switch between Analog and Digital: its time goes on
    s.elrs_link = 0x4321, show(v, s, 3, false, 0x4321), s.elrs_link = kSeed;
    fpv::ElrsView next(uart, air);
    show(next, s, 2, true);
    fpv::Overlay n;
    next.show(n, s, "Listening.");
    CHECK(n.quad.time == "0:09" || n.quad.time == "0:10");
    // its end not heard: it was so long as was heard; armed again meanwhile: not known since when
    g_now += 1800, show(next, s, 2, false), n = {}, next.show(n, s, "Listening.");
    CHECK(n.quad.time == "\xc2\xb7 FLIGHT 0:09" || n.quad.time == "\xc2\xb7 FLIGHT 0:10");
    show(next, s, 5, true), g_now += 1800, show(next, s, 2, true), n = {}, next.show(n, s, "Listening.");
    CHECK(n.quad.head.text == "ARMED" && n.quad.time.empty());
    s.elrs_link = -1;
  }
  { // the HUD: the same link's panel; the sticks it leans with only for a HUD that moves, also with the Ground OSD off
    fpv::Air air;
    fpv::ElrsView v(uart, air);
    s.stick_link = -1;
    show(v, s, 2, true);
    const auto look = [&](bool hud, bool moves, bool ground) {
      s.hud = hud, s.hud_moves = moves, s.ground_osd = ground;
      fpv::Overlay o;
      v.show(o, s, "Listening.");
      return o;
    };
    fpv::Overlay o = look(true, true, true);
    CHECK(o.quad.head == (fpv::Figure{"ARMED", 1}) && o.quad.unit == "% heard" && o.quad.rows.size() == 1 && o.lean[0] >= 0 && o.sticks[0] >= 0);
    o = look(true, true, false);
    CHECK(o.quad.empty() && o.sticks[0] < 0 && o.lean[0] >= 0);
    CHECK(look(true, false, true).lean[0] < 0 && look(false, true, true).lean[0] < 0);
    // the battery's warning stays as it runs empty; a flight controller that never knew the percentage shows none
    const auto says = [&](std::vector<uint8_t> f) { // (a CRSF frame without its checksum)
      f.push_back(fpv::crsf_crc(f.data() + 2, f.size() - 2));
      const int chunks = static_cast<int>(f.size() + 4) / 5;
      for (int c = 0; c < chunks; c++) { // (in chunks of 5 bytes; the last one is chunk 0)
        studio::elrs::Packet p{};
        p.t = p.t_utc = g_now += 0.03, p.rate_hz = 250, p.seed = kSeed, p.type = studio::elrs::kTelemetry, p.ota = 3;
        p.bytes[0] = studio::elrs::kTelemetry, p.bytes[1] = static_cast<uint8_t>((c + 1) % chunks << 2 | 2);
        for (size_t i = 0; i < 5 && static_cast<size_t>(c) * 5 + i < f.size(); i++)
          p.bytes[2 + i] = f[static_cast<size_t>(c) * 5 + i];
        v.links.add({p}, g_now, 80);
      }
      return look(true, true, true).quad;
    };
    const auto battery = [&](int percent, int dv = 140) { return says({0xc8, 10, 0x08, 0, static_cast<uint8_t>(dv), 0, 0, 0, 0, 0, static_cast<uint8_t>(percent)}); };
    fpv::HudPanel q = battery(0);
    CHECK(q.big == (fpv::Figure{"14.0"}) && q.beside.text.empty() && q.bars[0].full < 0);
    q = battery(5);
    CHECK(q.big.level == 2 && q.beside == (fpv::Figure{"5%", 2}));
    q = battery(0);
    CHECK(q.big.level == 2 && q.beside == (fpv::Figure{"0%", 2}) && q.bars[0].full == 0 && q.bars[0].level == 2);
    CHECK(battery(0, 99).big.text == fpv::hud_number("9.9", 4) && fpv::hud_number("9.9", 4) == "\xc2\xa0" "9.9"); // (the V stays where it was at 14.0)
    // the flight mode, and no more of it once it is old
    const auto flies = [](const fpv::HudPanel &h) {
      for (const auto &r : h.rows)
        for (const fpv::Figure &x : r)
          if (x.text == "ACRO")
            return true;
      return false;
    };
    CHECK(flies(says({0xc8, 7, 0x21, 'A', 'C', 'R', 'O', 0})));
    show(v, s, 10, true);
    CHECK(flies(look(true, true, true).quad));
    show(v, s, 10, true);
    CHECK(!flies(look(true, true, true).quad));
    s.elrs_link = kSeed, g_now += 5; // (nothing more comes from the one chosen)
    v.links.add({}, g_now, 80);
    o = look(true, true, true);
    CHECK(o.quad.head.level == 2 && o.quad.big.text.empty() && o.lean[0] < 0);
    v.links.clear(), v.links.add({}, g_now, 80);
    CHECK(look(true, true, true).menu.elrs_note.find("Looking for links") != std::string::npos);
    v.links.add({}, g_now, 80, true);
    CHECK(look(true, true, true).menu.elrs_note.find("cannot read") != std::string::npos);
  }
  { // the stick line: the picked link's sticks while it is armed; not one's that nobody picked, and not while the quad says that it levels itself
    for (const char *m : {"", "ACRO", "AIR", "ACRO*", "AIR*", "AIR!", "MANU", "OK", "WAIT", "WAIT*", "!ERR", "!ERR*"})
      CHECK(fpv::ElrsView::not_acro(m).empty());
    for (const char *m : {"STAB", "ANGL", "HOR", "HOR*", "RTH", "!FS!", "STAB!"})
      CHECK(!fpv::ElrsView::not_acro(m).empty());
    const auto run = [&](int link, const char *mode, bool on = true, bool armed = true, bool sim = false) {
      fpv::Air air;
      fpv::ElrsView v(uart, air);
      fpv::Settings u;
      if (sim)
        u.set_mode(2), u.uart = false, u.rx2 = fpv::Job::Elrs;
      u.line = on, u.elrs_link = link;
      show(v, u, 1, armed);
      if (*mode) { // (telemetry, as above)
        std::vector<uint8_t> f{0xc8, static_cast<uint8_t>(std::strlen(mode) + 3), 0x21};
        f.insert(f.end(), mode, mode + std::strlen(mode) + 1), f.push_back(fpv::crsf_crc(f.data() + 2, f.size() - 2));
        const int chunks = static_cast<int>(f.size() + 4) / 5;
        for (int c = 0; c < chunks; c++) {
          studio::elrs::Packet p{};
          p.t = p.t_utc = g_now += 0.03, p.rate_hz = 250, p.seed = kSeed, p.type = studio::elrs::kTelemetry, p.ota = 3;
          p.bytes[0] = studio::elrs::kTelemetry, p.bytes[1] = static_cast<uint8_t>((c + 1) % chunks << 2 | 2);
          for (size_t i = 0; i < 5 && static_cast<size_t>(c) * 5 + i < f.size(); i++)
            p.bytes[2 + i] = f[static_cast<size_t>(c) * 5 + i];
          v.links.add({p}, g_now, 80);
        }
      }
      show(v, u, 2, armed);
      fpv::Overlay o;
      v.show(o, u, "Listening.");
      return std::pair(v.line.on(), o.menu.line_note);
    };
    CHECK(run(kSeed, "ACRO") == std::pair(true, std::string()) && run(kSeed, "AIR").first);
    CHECK(!run(kSeed, "HOR").first && run(kSeed, "HOR").second.find("HOR,") != std::string::npos && !run(kSeed, "STAB").first && !run(kSeed, "ANGL").first);
    CHECK(run(kSeed, "").first && run(kSeed, "").second.find("acro only") != std::string::npos);
    CHECK(run(kSeed, "WAIT*").first && run(kSeed, "WAIT*").second.find("acro only") != std::string::npos); // (the last it said, before it was armed: no mode)
    CHECK(!run(-1, "ACRO").first && run(-1, "ACRO").second.find("your own link") != std::string::npos);
    CHECK(!run(kSeed, "ACRO", false).first && !run(kSeed, "ACRO", true, false).first && !run(kSeed, "ACRO", true, true, true).first);
  }
  { // a binding phrase whose link is not heard: a simulator gets nobody else's sticks
    fpv::UartSticks none([] { return std::vector<std::string>{}; }, false);
    fpv::Air air;
    fpv::ElrsView v(none, air);
    fpv::Settings u;
    fpv::Overlay o;
    v.show(o, u, "x");
    CHECK(v.links.wanted == -1);
    u.set_mode(2), u.uart = false, u.phrase = "mine", v.show(o, u, "x");
    CHECK(v.links.wanted == fpv::ElrsLinks::kNobody);
  }
  { // Sim, two radios on the air: the one shown is the one that flies, also when another is heard better
    fpv::UartSticks none([] { return std::vector<std::string>{}; }, false);
    fpv::Air air;
    fpv::ElrsView v(none, air);
    fpv::Settings u;
    u.set_mode(2), u.uart = false, u.rx2 = fpv::Job::Elrs;
    const auto type = [&](const char *phrase) { u.phrase = phrase, u.phrase_edits++; };       // (as Menu)
    const auto click = [&](int id) { u.elrs_link = id, u.phrase_over = u.phrase_edits; };
    const auto say = [&](uint16_t seed, int ota) {
      studio::elrs::Packet p{};
      p.t = p.t_utc = g_now += 0.004, p.rate_hz = 250, p.seed = seed, p.type = studio::elrs::kSticks, p.ota = ota;
      v.links.add({p}, g_now, 80);
    };
    const auto shown = [&] {
      fpv::Overlay o;
      v.show(o, u, "x");
      int id = -1;
      for (const fpv::LinkRow &r : o.menu.elrs)
        if (r.shown)
          id = r.id;
      return id;
    };
    const auto both = [&] {
      for (int i = 0; i < 100; i++)
        say(kSeed, 3), i % 5 ? void() : say(0x1111, 4);
    };
    v.links.followed = 0x1111, both();
    CHECK(v.links.flown() == 0x1111 && shown() == 0x1111);
    u.elrs_link = kSeed;
    CHECK(shown() == kSeed && v.links.flown() == kSeed);
    // a phrase typed after that, its radio off: nobody flies, and none is shown; one clicked then does
    type("mine");
    CHECK(shown() == -1 && v.links.flown() == -1);
    CHECK(u.elrs_link == kSeed); // (kept: the phrase is forgotten when fpvNOW ends, or with its last letter)
    { // (its UID goes to the adapter, which knows the link's hop order by it)
      uint64_t id = 0;
      for (const uint8_t b : studio::elrs::uid_of_phrase("mine"))
        id = id << 8 | b;
      CHECK(v.links.yours == id);
    }
    {
      fpv::Overlay o; // (Stick control does not take it either)
      v.show(o, u, "x");
      CHECK(o.menu.link_waits && o.menu.stick_note.rfind("First pick", 0) == 0);
    }
    type("");
    CHECK(shown() == kSeed && v.links.flown() == kSeed && v.links.yours == 0);
    type("mine"), shown(), click(0x1111);
    CHECK(shown() == 0x1111 && v.links.flown() == 0x1111);
    { // ... also after another mode
      u.set_mode(0), u.set_mode(2);
      fpv::ElrsView again(none, air);
      fpv::Overlay o;
      again.show(o, u, "x");
      CHECK(again.links.flown() == 0x1111);
    }
    // its radio is switched on: the one clicked goes on, until a phrase is typed again
    const auto uid = studio::elrs::uid_of_phrase("mine");
    const uint16_t own = static_cast<uint16_t>((uid[4] << 8 | uid[5]) ^ 3) & 0x3FFF;
    CHECK(studio::elrs::seed_matches(own, "mine"));
    say(own, 3);
    CHECK(shown() == 0x1111);
    u.set_mode(0), type(""), type("mine"), u.set_mode(2); // (in Analog: it counts here too)
    CHECK(shown() == own && v.links.flown() == own && u.elrs_link == own);
    // and taken away letter by letter: nobody else in between or after
    for (const char *less : {"min", "mi", "m", ""}) {
      type(less);
      CHECK(shown() == (*less ? -1 : own) && u.elrs_link == own);
    }
    // (Analog: the phrase leaves the link picked alone until its own is there)
    u.set_mode(0), u.elrs_link = kSeed, type("other"), shown();
    CHECK(u.elrs_link == kSeed);
  }
  { // a link that was picked, and its radio goes from ExpressLRS 3 to 4: by the same phrase it has another number then
    fpv::Air air;
    fpv::ElrsView v(uart, air);
    fpv::Settings u;
    const auto uid = studio::elrs::uid_of_phrase("mine");
    const int as3 = ((uid[4] << 8 | uid[5]) ^ 3) & 0x3FFF, as4 = ((uid[4] << 8 | uid[5]) ^ 4 << 8) & 0x3FFF;
    const auto hear = [&](int id) { show(v, u, 3, false, static_cast<uint16_t>(id)); };
    u.elrs_link = u.stick_link = as3;
    hear(as3), hear(kSeed);
    CHECK(u.elrs_link == as3 && u.stick_link == as3); // (somebody else's: no)
    for (int i = 0; i < 15; i++) { // (both at once: two radios, and the one that was picked stays)
      show(v, u, 0.1, false, static_cast<uint16_t>(as3)), show(v, u, 0.1, false, static_cast<uint16_t>(as4));
      CHECK(u.elrs_link == as3);
    }
    hear(as4);
    CHECK(u.elrs_link == as4 && u.stick_link == as4 && v.links.wanted == as4);
    hear(as3); // (and back)
    CHECK(u.elrs_link == as3);
    u.stick_link = kSeed, hear(as4); // (the menu is another one's)
    CHECK(u.elrs_link == as4 && u.stick_link == kSeed);
    // with the phrase typed the same, the menu too, and not by turns while the old number is still in the list
    u.stick_link = as4, u.phrase = "mine", u.phrase_edits++;
    for (const int id : {as3, as4, as3}) {
      hear(id);
      for (int i = 0; i < 40; i++) {
        show(v, u, 0.025, false, static_cast<uint16_t>(id));
        CHECK(u.elrs_link == id && u.stick_link == id);
      }
    }
    g_now += 3, v.links.add({}, g_now, 80); // (both silent)
    fpv::Overlay o;
    v.show(o, u, "Listening."), hear(as4);
    CHECK(u.elrs_link == as4 && u.stick_link == as4);
  }
  { // for Record on arm: armed or not, of the picked link only (of none picked: the one shown can be another pilot's), and not once it is lost
    fpv::Air air;
    fpv::ElrsView v(uart, air);
    fpv::Settings u;
    u.ground_osd = false; // (nothing to do with what is shown)
    const auto armed = [&] {
      fpv::Overlay o;
      v.show(o, u, "Listening.");
      CHECK(o.menu.arm_heard == o.armed.has_value()); // (the setting's words)
      return o.armed;
    };
    CHECK(!armed());
    show(v, u, 1, true);
    CHECK(!armed());
    u.elrs_link = 0x4321;
    CHECK(!armed());
    u.elrs_link = kSeed;
    CHECK(armed() == std::optional(true));
    show(v, u, 1, false);
    CHECK(armed() == std::optional(false));
    g_now += 8, v.links.add({}, g_now, 80);
    CHECK(!armed());
  }
  { // the receiver on a serial port moves the menu, whatever the system clock says
    const int radio = posix_openpt(O_RDWR | O_NOCTTY | O_NONBLOCK);
    grantpt(radio), unlockpt(radio);
    const std::string port = ptsname(radio);
    const int kept = open(port.c_str(), O_RDWR | O_NOCTTY);
    termios2 t{};
    ioctl(kept, TCGETS2, &t), t.c_lflag &= ~static_cast<tcflag_t>(ECHO), ioctl(kept, TCSETS2, &t);
    fpv::UartSticks wired([&] { return std::vector<std::string>{port}; }, false);
    fpv::Air air;
    fpv::ElrsView v(wired, air);
    fpv::Settings u;
    u.uart = true, u.stick_link = 0;
    const auto say = [&](std::vector<uint8_t> f) { // (type and payload)
      f.push_back(fpv::crsf_crc(f.data(), f.size())), f.insert(f.begin(), {0xC8, static_cast<uint8_t>(f.size())});
      CHECK(write(radio, f.data(), f.size()) == static_cast<ssize_t>(f.size()));
    };
    const auto hold = [&](bool right, double seconds) { // the throttle low, roll to the right or not: how often it selected
      int n = 0;
      for (const double end = g_now + seconds; g_now < end; g_now += 0.025) {
        const int ch[5] = {right ? 1811 : 992, 992, 172, 992, 191};
        std::vector<uint8_t> d(23);
        d[0] = 0x16;
        for (size_t c = 0; c < 5; c++)
          for (size_t b = 0; b < 11; b++)
            if (ch[c] >> b & 1)
              d[1 + (11 * c + b) / 8] |= static_cast<uint8_t>(1 << (11 * c + b) % 8);
        say({0x14, 40, 0, 90, 12, 0, 5, 2, 0, 0, 0}), say(d);
        wired.tick(fpv::boot_s());
        fpv::Overlay o;
        v.show(o, u, "");
        n += o.nav == fpv::Nav::Select;
      }
      return n;
    };
    CHECK(hold(false, 1) + hold(true, 1) + hold(false, 6) == 0); // (the throttle has to be low for five seconds)
    CHECK(hold(true, 0.3) == 1 && hold(false, 0.3) == 0);
    fpv::Overlay seen;
    v.show(seen, u, "");
    CHECK(seen.armed == std::optional(false)); // (one receiver: no link to pick)
    for (const double by : {5.0, -900.0}) { // (set: nothing starts anew)
      g_now += by, g_boot -= by;
      CHECK(hold(true, 0.3) == 1 && hold(false, 0.3) == 0);
    }
    g_now += 100; // (the computer slept: it does)
    CHECK(hold(false, 1) + hold(true, 1) == 0);
    close(kept), close(radio);
  }
  std::printf(g_fail ? "%d failed\n" : "ok\n", g_fail);
  return g_fail ? 1 : 0;
}
