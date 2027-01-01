// fpvDROID decoder: the drawing half of decode(), which may have a thread of its own (DecoderOpts::draw_thread).
//
// decode() is two kinds of work. Tracking: the sync path, the line grid, the levels, and as each line ends that line
// onto the pixel grid with its colour band and its burst (LineSeparator::take). Drawing: the line's colour onto the
// reference and against the frame before (LineSeparator::turn), the 3-line comb, the noise filter and the pixels
// (draw), and of the rows the frame (FieldFrames: smooth lines, strips) and the sink. Drawing takes nothing but what
// tracking hands it and gives nothing back, so the decoder calls it through here, each call a command: run at once, on
// the caller's thread, or put in a ring that a second thread runs in the same order. Either way every part of the
// drawing sees the same calls in the same order: the pictures are the same to the bit.
//
// On a small core decode() does not fit one thread (a Cortex-A55 at 1.8 GHz: 1.3 s of it for a second of PAL), and its
// two halves are about as large as each other.
//
// With the thread: the last of it, the fields into the frame with the sink and the keeper, has one of its own again (FieldFrames): on that
// core the drawing with them was still a little more than one thread's.
//
// With the thread: the sink and the keeper are called on the last one. No more than kAhead lines are in flight; the tracking
// waits for the drawing when they are, so the ring adds a millisecond to a picture's delay at the most (16 lines of
// 64 us), and that only while the drawing is behind. What changes all the lines at once (a new standard, the lines
// forgotten, a restart) waits until the drawing has caught up and is done by the caller itself.
#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <thread>
#include <utility>

#ifdef __linux__
#include <pthread.h>
#endif

#include "deinterlace.h"
#include "filter_colour.h"
#include "line_separator.h"

namespace kp {

class DrawStage {
public:
  // thread: DecoderOpts::draw_thread. half: the comb in 16-bit floats. fs: the sample rate where the channel filter
  // sits. The rest: FieldFrames'.
  DrawStage(bool thread, bool half, double fs, int width, bool fields, FrameSink sink, PictureKeeper keep)
      : _filter(fs), _sep(LineSeparator::make(_filter, half, thread ? kAhead : 0)),
        _out(width, fields, std::move(sink), std::move(keep), thread) {
    if (thread) _worker = std::thread([this] { run(); });
  }
  ~DrawStage() {
    if (!_worker.joinable()) return;
    post({.op = Cmd::quit});
    _worker.join();
  }

  // ---- all the lines at once: the drawing catches up first ----
  void set_std(const VideoStd &s) {
    idle();
    _out.set_std(s);
    _sep->set_std(s);
    _filter.set_std(s);
  }
  void forget() {
    idle();
    _sep->forget();
  }
  void restart() {
    idle();
    _out.restart();
  }

  // ---- a line has ended: LineSeparator's calls, the tracking's part of each done here and now ----
  int lag() const { return _sep->lag(); }
  std::optional<Burst> take(const SampleRings &R, double ls, LineSeparator::Place at, const BrightnessScale &scale) {
    room();
    return _sep->take(R, ls, at, scale);
  }
  void refer(const LineColour &c) {
    _sep->refer(c);
    line();
  }
  void pass(LineSeparator::Place at) {
    room();
    _sep->pass(at);
    line();
  }
  // Row k of the field in hand: drawn (LineSeparator::draw into FieldFrames::row(k, held), and FieldFrames::drawn(k, t,
  // pic) if it was), or lost.
  void draw(int64_t k, bool held, BlackWhite bw, double t, PictureOpts pic) {
    post({.op = Cmd::draw, .held = held, .pic = pic, .k = k, .a = bw.black, .b = bw.white, .t = t});
  }
  void lost_row(int field, int64_t k) { post({.op = Cmd::lost, .field = field, .k = k}); }
  void sync_snr(float snr) { post({.op = Cmd::snr, .a = snr}); }
  // The channel filter the samples now coming went through, for the comb's colour (FilterColour::set_filter).
  void filtered_by(ChannelFilter::Shape f) {
    if (f.width == _shape.width && f.centre == _shape.centre) return;
    _shape = f;
    post({.op = Cmd::filter, .a = f.width, .b = f.centre});
  }
  // ---- the fields: FieldFrames' calls ----
  void begin(int field, PictureOpts pic) { post({.op = Cmd::begin, .pic = pic, .field = field}); }
  void discard() { post({.op = Cmd::discard}); }
  uint64_t frames() const { return _out.frames(); }
  // A row that the caller draws itself (the notch chain, which reads the rings), and that it has: the drawing has
  // nothing to do meanwhile.
  uint32_t *row(int64_t k, bool held) {
    idle();
    return _out.row(k, held);
  }
  void drawn(int64_t k, double t, PictureOpts pic) { _out.drawn(k, t, pic); }

private:
  // Lines that may be in flight: taken and not yet turned. (And as many more the comb keeps: LineSeparator::make.)
  static constexpr int kAhead = 16;
  struct Cmd {
    enum Op : uint8_t { line, draw, lost, snr, filter, begin, discard, quit } op;
    bool held = false;
    PictureOpts pic{};
    int field = 0;
    int64_t k = 0;
    float a = 0, b = 0;  // draw: the black and white points; snr; filter: its width and middle
    double t = 0;
  };
  // (a line makes four commands at the most: itself, its row, the sync's noise, a field's begin)
  static constexpr uint32_t kRing = 128;
  static_assert(kRing >= 4 * (kAhead + 1) && (kRing & (kRing - 1)) == 0);

  void exec(const Cmd &c) {
    switch (c.op) {
      case Cmd::line: _sep->turn(); break;
      case Cmd::draw:
        if (_sep->draw(_out.row(c.k, c.held), BlackWhite{c.a, c.b})) _out.drawn(c.k, c.t, c.pic);
        break;
      case Cmd::lost: _sep->lost_row(c.field, c.k); break;
      case Cmd::snr: _sep->sync_snr(c.a); break;
      case Cmd::filter: _filter.set_filter({c.a, c.b}); break;
      case Cmd::begin: _out.begin(c.field, c.pic); break;
      case Cmd::discard: _out.discard(); break;
      case Cmd::quit: break;
    }
  }

  // ---- the caller's side ----
  void post(const Cmd &c) {
    if (!_worker.joinable()) return exec(c);
    wait_until([&] { return _posted - _done.load(std::memory_order_acquire) < kRing; });
    _ring[_posted % kRing] = c;
    _to_do.store(++_posted, std::memory_order_release);
    _to_do.notify_one();
  }
  void line() {
    _lines++;
    post({.op = Cmd::line});
  }
  // There is room for a line more in flight; and the drawing has nothing left to do.
  void room() {
    if (_worker.joinable()) wait_until([&] { return _lines - _turned.load(std::memory_order_acquire) < kAhead; });
  }
  void idle() {
    if (_worker.joinable()) wait_until([&] { return _done.load(std::memory_order_acquire) == _posted; });
  }
  // (The drawing says so, _woken, when it has nothing left to do and at every kAhead / 2 lines turned, after all else it
  // says: one of the two comes while the caller waits for any of the three above, and it is not woken for each line.)
  template <class F> void wait_until(F there) {
    for (;;) {
      const uint32_t woken = _woken.load(std::memory_order_acquire);
      if (there()) return;
      _woken.wait(woken, std::memory_order_acquire);
    }
  }

  // ---- the drawing's thread ----
  void run() {
#ifdef __linux__
    pthread_setname_np(pthread_self(), "draw");  // (for top and a profiler)
#endif
    for (uint32_t at = 0;;) {
      const uint32_t to_do = _to_do.load(std::memory_order_acquire);
      if (to_do == at) {
        _to_do.wait(at, std::memory_order_acquire);
        continue;
      }
      for (; at != to_do; at++) {
        const Cmd &c = _ring[at % kRing];
        if (c.op == Cmd::quit) return;
        exec(c);
        bool wake = false;
        if (c.op == Cmd::line) {
          const uint32_t turned = _turned.load(std::memory_order_relaxed) + 1;
          _turned.store(turned, std::memory_order_release);
          wake = turned % (kAhead / 2) == 0;
        }
        _done.store(at + 1, std::memory_order_release);
        if (wake || at + 1 == _to_do.load(std::memory_order_acquire)) {
          _woken.store(_woken.load(std::memory_order_relaxed) + 1, std::memory_order_release);
          _woken.notify_one();
        }
      }
    }
  }

  FilterColour _filter;  // what the channel filter took of the colour, as the comb's lines in hand went through it
  std::unique_ptr<LineSeparator> _sep;
  FieldFrames _out;
  ChannelFilter::Shape _shape;  // filtered_by(): as last said
  // The ring: commands the caller has put (its own count, and the same for the thread to see), and those run; the
  // lines among them likewise.
  Cmd _ring[kRing];
  uint32_t _posted = 0, _lines = 0;
  std::atomic<uint32_t> _to_do{0}, _done{0}, _turned{0};
  std::atomic<uint32_t> _woken{0};  // counted up where the caller may be waiting for what has just been done
  std::thread _worker;  // (none: every command is run as it is put)
};

}  // namespace kp
