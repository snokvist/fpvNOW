// SPDX-License-Identifier: GPL-2.0-only
// The computer's own Wi-Fi card as a receiver, where it is one fpvNOW knows: in the menu's Signal tab with the jobs it can
// do, taken from Wi-Fi for as long as it has one, then given back. The viewers share it.
#pragma once
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "../third_party/wsdr-studio/kp/line_quality.h"

namespace fpv {

class Adapter;
class Picture;
struct Field;
class StickLine;

class Card {
public:
  Card(std::string n, std::string t, std::string b) : name(std::move(n)), tag(std::move(t)), band(std::move(b)) {}
  virtual ~Card() = default; // (back to Wi-Fi first)
  const std::string name, tag; // tag: its figures' name over the picture
  const std::string band;      // how much of ExpressLRS's band it hears, in the menu's words
  virtual bool on() const = 0; // fpvNOW has it now (receiving, or the link on it), not Wi-Fi
  virtual std::unique_ptr<Adapter> open(int slot, double gain_db, const kp::PictureOpts &opts, Picture &pic) = 0; // (on; parked until its job; throws)
  virtual void want(bool on) = 0;      // (its Adapter closed first, for Wi-Fi). One that failed: tried again at the next call
  virtual bool settle() = 0;           // often: true once when a switch is over and went well
  // The digital link on it, in place of receiving. Its name as an adapter of now_link; "": it cannot carry one
  virtual std::string link_adapter() const { return ""; }
  virtual bool link(const std::vector<std::string> &) { return false; } // now_link's command line, run until want(false); false: not now, words() says why
  virtual bool can_link() const { return false; }                       // false: it cannot be had now, and that does not pass by itself: words() says why
  virtual bool elrs() const { return true; } // it can listen for ExpressLRS
  virtual bool elrs_in_analog() const { return elrs(); } // ... in Analog too (an AIC8800D80 has the picture there)
  virtual bool linking() const { return false; }                        // it runs, or the card is not back from it yet
  // The Signal tab's
  std::string title() const { return "Built-in Wi-Fi \xc2\xb7 " + name; }
  virtual std::string game() const { return ""; } // a simulator's
  virtual double plain() const { return 0; }               // ... which gives its picture as it is, with no signal (Video::Picture): so many a second; 0: not now
  virtual int plain_lines() const { return 0; }            // ... of so many lines
  virtual bool take(Field &) { return false; }             // ... the newest of them, as Picture::take; the window's thread. What is waited on is Picture::fd all the same
  virtual bool wide() const { return false; }              // ... whose camera is a 16:9 one
  virtual const StickLine *stick_line() const { return nullptr; } // ... and its quad's sticks, for that
  virtual std::string words() const = 0; // why it has no job done now; "": it is on
  virtual std::string idle_words() const { return "Taken from Wi-Fi, not used here"; }
};

std::unique_ptr<Card> find_card(); // null: none

// A line of a program's output that can say why it ended: devourer's warnings and notes are about something else (it says them at each start)
inline bool says_why(const std::string &line) {
  return !line.empty() && (line.rfind("devourer [", 0) != 0 || line.rfind("devourer [E]", 0) == 0);
}

// A script as root (sudo -n where fpvNOW is not: never a prompt), in a session of its own (a Ctrl+C for fpvNOW does not stop
// it half way): its output to stderr, each line to `line` too; its exit status when it is over
int run_script(const std::string &cmd, const char *tag, const std::function<void(const std::string &)> &line);

} // namespace fpv
