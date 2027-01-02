// SPDX-License-Identifier: GPL-2.0-only
// The picture: one or two RTL8812BUs on one analog transmitter, each decoded by fpvDROID's decoder (both antennas
// joined by its Combiner), merged line by line (wsdr-studio's kp::FieldMerge), the newest field kept for the screen.
// The chain is wsdr-studio's video tap (src/video.cpp there), without the server.
#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <complex>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <span>
#include <thread>
#include <vector>

#include "../third_party/wsdr-studio/kp/field_merge.h"
#include "../third_party/wsdr-studio/kp/line_quality.h"
#include "receiver.h"
#include "stream88xx.h"
#include "elrs_links.h"
#include "elrs_hopper.h"
#include "elrs_slots.h"
#include "fm_sound.h"
#include "scan.h"
#include "sound_trap.h"

namespace fpv {

struct GpuFrame;
class Recorder;
class Sound;
struct PciFeed;
struct Plugged;

double now_s(); // the system clock, s (the adapters' capture times are on it)
double steady_s(); // a clock that is never set, s: for what is to happen in a while, or happened a while ago
double boot_s();   // ... that goes on while the computer sleeps: for what must notice that nobody looked meanwhile

// The calling thread to real-time priority (SCHED_FIFO 5: below waybeam-sdr's USB stream thread, 10), where allowed (root,
// CAP_SYS_NICE or an rtprio limit), else nice -10, else as it is. Returns what it got: "real-time", "nice -10" or
// "normal". On a busy machine a decoder at normal priority wakes late and its share of a core shrinks.
const char *raise_priority();

// The newest whole field, for the screen: written by the decoders, taken by the screen's thread.
struct Field {
  std::vector<uint8_t> px; // RGBX, width x height (line-doubled: a field's lines and the ones between)
  int width = 0, height = 0;
  int y0 = 0, y1 = 0; // the rows new since the last take: a whole field [0, height), or strips
  double t_first = 0, t_last = 0; // capture times of the first and last of those rows (system clock)
  double t_decoded = 0;           // when it was ready (system clock)
  std::vector<float> q;           // each row's noise over carrier (kp::LineQuality; kNone: unknown), height of them
  uint64_t seq = 0;
  // For Fine lines (fine_lines.h): the newest field, counted up, whose rows are [0, done) (below them the one before's, in
  // strips); upper: its own lines are the even ones
  uint64_t field = 0;
  int done = 0;
  bool upper = false;
  bool layered = false;           // it is in the display's layer, in place of px (picture_layer.h)
  std::shared_ptr<GpuFrame> gpu;  // digital video: the picture, in place of px (h265.h)
};

class PictureLayer;

class Picture {
public:
  // strips: the fields in parts, each as it is decoded (merged in parts too: kp::FieldMerge::strip), else whole
  // rec: gets each whole field and the sound while it records; sound: plays that
  Picture(int adapters, bool strips, Recorder &rec, Sound &sound);
  ~Picture();
  // Decoder threads: adapter i's whole field, with its rows' noise over carrier; or none of moment t (searching).
  // upper: its own lines are the even ones
  void field(int i, const kp::Frame &f, std::span<const float> q, bool upper);
  void none(int i, double t);
  void leave(int i); // adapter i gives no more fields (closed): not waited for
  void strip(int i, const kp::Frame &f, std::span<const float> q, bool upper); // (strips; q: the frame's rows, as for field())
  std::vector<float> shares(); // how much of the merged picture each adapter gave, [0, 1]: over the last half second
  // The transmitter's sound: from the adapter that gives most of the picture. On that one's own thread; t: when its end came
  bool sound_from(int i) const { return _best == i; }
  void sound(const int16_t *s, size_t n, bool silent, double t, double carrier);
  void game_sound(const int16_t *s, size_t n, int rate, double t); // ... and its sound, of any video: likewise
  void plain(const std::shared_ptr<GpuFrame> &f, double t); // Sim's picture as it is (a small board), shown past this: only recorded
  bool has_sound() const { return now_s() - _heard < 1; } // (there is one now)
  bool strips() const { return _strips; }
  void set_layer(PictureLayer *l); // null: none. One adapter's pictures go there
  void set_strips(bool on); // (then the decoders anew: Adapter::set_picture)
  // The transmitter's sound carrier taken out of the picture (sound_trap.h); at once
  bool sound_trap() const { return _trap; }
  double sound_carrier() const { return _carrier; } // (Hz) where the sound was heard last: every adapter's trap is there
  void set_sound_trap(bool on) { _trap = on; }
  // The screen's thread: an fd that is readable once a new field is in (eventfd), and the newest one (swapped with
  // `into`'s storage); false: none new since the last take
  int fd() const { return _efd; }
  bool take(Field &into);
  uint64_t fields() const { return _seq; }

private:
  kp::FieldMerge merge(); // (with its sink: into _newest)
  void share(int only);
  void out(const kp::Frame &f, std::span<const float> rows, int only); // (under _m; only: the one adapter it is from, -1: the merge's) a whole field, or a strip's rows, into _newest; rows: each row's noise over carrier
  std::mutex _m;
  int _adapters;
  kp::FieldMerge _merge;
  Field _newest;
  PictureLayer *_layer = nullptr;
  uint8_t *_rows = nullptr; // the picture in hand goes there, its rows [0, _in_layer) have
  int _in_layer = 0;
  enum class Way { Window, Layer, None } _way = Way::Window; // where the field in hand goes, from its first row on (None: the layer changed in its midst)
  double _began = 0;        // (its first row's capture time)
  bool into_layer(const kp::Frame &f, int only); // (under _m)
  void record(const kp::Frame &f);               // (under _m) its new rows
  uint32_t _gave = 0;        // the adapters that have given whole fields, a bit each
  bool _new = false;
  std::atomic<bool> _strips;
  std::atomic<bool> _trap{false};
  uint64_t _seq = 0, _field = 0;
  // Which side the adapters' last fields were of, by the capture time of their first row (the merge does not say)
  struct Side {
    double t = 0;
    bool upper = false;
  };
  std::array<Side, 32> _sides; // (the merge keeps at most 8 fields waiting, of each adapter)
  size_t _side = 0;
  bool _upper = false; // of the field coming out of the merge
  void note_side(const kp::Frame &f, bool upper) {
    if (f.y0 == 0)
      _sides[_side++ % _sides.size()] = {f.times.t_first, upper};
  }
  Recorder &_rec;
  std::vector<uint8_t> _rec_px; // the field being recorded, its lines so far
  Sound &_sound;
  std::atomic<int> _best{0};
  std::atomic<double> _heard{0}, _carrier{6.5e6};
  std::vector<float> _shares; // (shares(): smoothed)
  int _efd;
};

class Adapter;
// Where a simulator's banks go: to the adapter that shows them, while there is one (sim_card.h)
struct BankSink {
  std::mutex m;
  Adapter *to = nullptr;
};

// One adapter: its receiver and its decoder on two threads of their own (the receiver's sink only copies the banks:
// its thread is the USB one).
class Adapter {
public:
  // pid: the USB adapter's `at` (Plugged::chip), or the MediaTek card's (wsdr::mt_card_pid). 40 MS/s, both antennas; for ExpressLRS
  // a MediaTek card 80 MS/s, one chain, or 20 of both (listen_elrs). freq_hz 0: none yet (parked until tune()); agc: automatic gain (one on USB:
  // steer_gain() from gain_db, as its chip's own control streaks analog video; a MediaTek card: its chip's), else
  // gain_db; opts: the decoder's
  Adapter(int index, uint16_t pid, const Plugged *at, double freq_hz, bool agc, double gain_db, const kp::PictureOpts &opts, Picture &pic);
  // Or one on USB that did not open: lost(), until reopen()
  Adapter(int index, uint16_t pid, double freq_hz, double gain_db, const kp::PictureOpts &opts, Picture &pic);
  // Or a recording instead of an adapter (wsdr-studio's two-antenna recordings: PREFIX.u64, the LA words, 40 MS/s,
  // centre from PREFIX.json, else 5805 MHz, PREFIX.banks: each bank's capture time), played at its own pace from `start`
  // on: a bank's capture time there plus (the time now at the start - base), so recordings made together stay together
  // (round and round over [base, base + span))
  Adapter(int index, const std::string &replay, double freq_hz, const kp::PictureOpts &opts, Picture &pic, double start,
          double base, double span);
  // Or a PCIe card, whose samples another program puts in `feed` (pci_card.h): 20 MS/s, both antennas; parked until tune()
  // card: beside pci_rx, whose core is kept free (bind_to_core); else from a simulator (sim_card.h)
  Adapter(int index, PciFeed &feed, double gain_db, const kp::PictureOpts &opts, Picture &pic, bool card = true);
  // Or a simulator (sim_card.h), which calls bank() by way of `from`; it sends no sound. feed: its frequency and gain alone
  // aic: or an AIC8800D80 (aic_card.h), likewise: one antenna, 4+4 bits a sample (aic_samples.h), its chip's gain control when Automatic (want_igi -1, else dB)
  Adapter(int index, PciFeed &feed, std::shared_ptr<BankSink> from, double gain_db, const kp::PictureOpts &opts, Picture &pic, bool aic = false);
  // A bank for the decoder, copied; false: it was written over meanwhile (whole() is asked after the copy), and is left out
  template <class Whole> bool bank(const uint8_t *data, size_t bytes, const wsdr::BankMeta &m, Whole whole) {
    std::unique_ptr<Bank> b = spare();
    b->data.resize(bytes);
    std::memcpy(b->data.data(), data, bytes);
    b->bytes = bytes, b->meta = m;
    const bool ok = whole();
    give(std::move(b), ok);
    return ok;
  }
  static double first_time(const std::string &replay); // the recording's first bank's capture time (0: none)
  static double last_time(const std::string &replay);  // ... and its last sample's
  ~Adapter();
  std::string describe() const;
  uint64_t lost_banks() const; // the receiver's (the computer collected them too late) and ours
  kp::DecoderStats stats() const; // (never waits for the decoder)
  std::string status() const; // the receiver's state, banks so far, the level of path A (dBFS), the hardware centre
  // How old the samples were at the most when demod() and decode() took them, ms, since this was last asked
  std::string behind();
  bool lost() const;          // the adapter is gone or has given up (for good), or is being opened again
  void let_go();              // a lost one's old connection closed: it holds its USB port's lock, whichever adapter is there next
  void reopen(const Plugged &at); // a lost one on USB, back (or another of its chip()): opened again as it was set; throws (then still lost)
  void reopen();                  // the same for a MediaTek card (one that hangs: seconds)
  uint16_t pid() const { return _pid; }  // (on USB: Plugged::chip)
  const char *model() const { return _mt ? "MT7921AU" : "RTL8812BU"; } // (on USB)
  uint64_t banks() const { return _rx.status().banks; } // since it was opened
  float picture_db() const { return _picture_db; } // its last picture's lines' median S/N (dB; NaN: none yet)
  int gain_max() const;
  int gain_now() const; // the receiver's gain as set now (dB; Auto: as steered), or -1: its chip's own (a MediaTek card)

  // Live changes, from any thread
  void tune(double hz);                       // watch hz: a retune, and the decoder anew
  void set_gain(double db);                   // (a recording, and a MediaTek card, whose chip has its own control: nothing)
  // Automatic gain, called once a second: one on USB on the picture to about -12 dBFS when its level is above -7 dBFS
  // (where its receiver starts to saturate, at about -3.4: measured) or below -22 (one short glitch a step); scans and
  // ExpressLRS at set_gain's
  void steer_gain();
  void set_picture(const kp::PictureOpts &o); // the decoder anew with these (strips: the Picture's)
  void park();                                // no decoding (another adapter scans): the merge is not to wait for it
  void scan();                                // scan with this adapter, then parked until tune() (a recording: nothing found)
  // ExpressLRS: its links to `to`; until tune(). A Realtek adapter has the whole band folded into 5 MS/s, and reads one link (ElrsLinks::wanted) slot by
  // slot (ElrsSlots); a MediaTek card has all of it as it is; an AIC8800D80 hears a quarter of it, and goes along with the link (ElrsHopper): where to, hop is told.
  void listen_elrs(ElrsLinks *to);
  std::function<void(ElrsHopper::Tune)> hop; // (an AIC8800D80's: set before listen_elrs(); called on its decoder's thread)
  bool too_slow_for_elrs() const; // its USB 2 link does not carry 5 MS/s
  struct ScanState {
    bool done = false; // a scan has ended (since the last scan())
    int step = 0, steps = 0;
    double mhz = 0; // where it is
    std::vector<Scanner::Found> found;
  };
  ScanState scan_state() const;

private:
  void reopen(uint16_t pid, int bus, const std::string &port);
  struct Bank {
    std::vector<uint8_t> data;
    size_t bytes = 0;
    wsdr::BankMeta meta;
  };
  void run();
  void push(const uint8_t *data, size_t bytes, const wsdr::BankMeta &m) { // (the receiver's sink: copies only)
    bank(data, bytes, m, [] { return true; });
  }
  std::unique_ptr<Bank> spare();                 // bank(): room for one,
  void give(std::unique_ptr<Bank> b, bool whole); // ... and to the decoder with it (or back, not whole)
  std::shared_ptr<BankSink> _from; // (a simulator's)
  void replay(std::string path, double start, double base, double span);
  void read_feed(); // (_player)
  bool _replaying = false;
  PciFeed *_feed = nullptr;
  bool _aic = false;
  size_t samples(const Bank &b) const { return _aic ? b.bytes : b.bytes / 8; }
  bool _bind = false; // its decoder threads to their core (bind_to_core)
  std::thread _player;
  void decode(const Bank &b);
  void scan_bank(const Bank &b); // (_thread)
  void elrs_bank(const Bank &b); // (_thread)
  void hop_bank(const Bank &b);  // (_thread) ... an AIC8800D80's
  void unpack_a(const Bank &b);  // (_thread) path A to _a
  void retune(double hz, int rate_sel = 1);
  // Each adapter's work on two threads (a busy machine slows one; it must keep up at 40 MS/s): _thread unpacks, joins
  // the antennas, runs the demodulator (FrontEnd::demod) and has the sound and the Sound filter,
  // _decoder the line quality and the picture decoder (FrontEnd::decode), as fpvDROID's FrontEnd allows
  struct Job {
    std::vector<std::complex<float>> a; // the joined samples (for the line quality; an AIC8800D80's: every kThin-th)
    size_t n = 0;                       // how many there were
    kp::Demodulated d;                  // the discriminator's output, and the samples lost just before it (its cut)
  };
  void decoder();
  void drain(); // (_thread) wait until _decoder has done every job
  void note_picture(); // (_decoder) picture_db from _q
  void note_stats(const kp::DecoderStats &s); // stats()
  FmSound _fm; // (_thread; an AIC8800D80's: _sound_thread)
  // An AIC8800D80's sound on a thread of its own: on its small processor _thread has the whole of a core to do without it. What _thread has for it
  struct Heard {
    std::vector<float> d; // the discriminator's output, a copy: the Sound filter works in place
    size_t lost = 0;      // samples missing before it
    double t_end = 0;
  };
  void hear(const float *d, size_t n, size_t lost, double t_end); // the sound out of it, to the Picture
  void sound_thread();
  std::mutex _hm; // the two queues and _hstop
  std::condition_variable _hcv;
  std::deque<Heard> _heard, _hspare;
  bool _hstop = false;
  size_t _unheard = 0; // (_thread) samples that were not given to it, since the last that were
  std::thread _sound_thread;
  SoundTrap _trap; // (_thread)
  std::vector<float> _sorted;
  std::mutex _jm;
  std::condition_variable _jcv, _jdone;
  std::deque<std::unique_ptr<Job>> _jobs, _jspare;
  bool _jbusy = false;
  bool _follow = false; // (under _fe_m) the decoder follows a weak carrier
  float _locked = 1;    // ... the share of its lines locked, averaged
  std::thread _decoder_thread;

  int _i;
  uint16_t _pid = 0;
  bool _mt = false; // a MediaTek card, or the MT7921AU
  bool _bu = false; // an RTL8812BU, or its recording: its clock's line is in the stream (adapter_lines.h)
  std::atomic<double> _freq;
  enum class Mode { Watch, Park, Scan, Elrs };
  std::atomic<Mode> _mode{Mode::Watch};
  std::atomic<bool> _redo{false}, _scan_req{false}; // the decoder anew at the next bank; a scan to begin (_scan_m)
  mutable std::mutex _set_m; // the receiver's settings and the decoder's, as last set
  wsdr::RxSettings _rs;
  wsdr::RxCaps _caps;            // the receiver's, as opened (_set_m: its own may be changing, in reopen())
  std::atomic<bool> _away{false}; // let_go() to the end of reopen(): nothing to set but _rs
  wsdr::RxSettings for_chip() const;
  void apply(); // (under _set_m)
  kp::PictureOpts _opts;
  Scanner _scanner; // (_thread)
  // ExpressLRS (_thread): the scanner, made afresh on a new run, the next bank due, the links
  std::unique_ptr<studio::elrs::Scanner> _es;
  uint32_t _es_gen = ~0u;
  uint64_t _es_next = 0;
  std::atomic<bool> _es_fresh{false};
  std::atomic<ElrsLinks *> _elrs{nullptr};
  std::atomic<bool> _folds{false};    // _slots reads: all adapters, but not recordings and a simulator's
  std::atomic<double> _elrs_fs{0};    // ... at so many samples a second: 5 million (Realtek), 20 (an MT7922: RxCaps::folds20) or 80
  ElrsSlots _slots;
  std::unique_ptr<ElrsHopper> _hopper; // (an AIC8800D80's, in place of the two)
  std::vector<int8_t> _iq;
  unsigned _turn = 0; // of the samples, against ElrsSlots::kShift: ten of them are once round
  std::vector<studio::elrs::Packet> _pk;
  // The step's banks: at its hardware centre (the chip's 5 MHz grid), and of its own retune (past the settings generation
  // before it) unless the centre did not change (then waybeam-sdr goes on streaming: the run is the step's)
  uint32_t _scan_cfg = 0;
  double _scan_hw = 0;
  bool _scan_same = false;
  void next_step(const wsdr::BankMeta &now); // (_thread, under _scan_m) the scan's next retune, or its end
  void set_mode(Mode m);                     // (and no scan to begin)
  mutable std::mutex _scan_m; // the scan's state, _mode's changes and _scan_req
  ScanState _scan_st;
  Picture &_pic;
  wsdr::Receiver _rx;
  std::mutex _m;
  std::condition_variable _cv;
  std::deque<std::unique_ptr<Bank>> _queue, _spare;
  std::atomic<bool> _stop{false};
  std::atomic<uint64_t> _lost{0};
  std::atomic<float> _late_demod{0}, _late_decode{0}; // the most since behind() was last asked, s
  bool _skips = false; // (_thread) _decoder is too far behind: no more for it until it is through with what it has
  std::thread _thread;
  // the decoder (its halves on _thread and _decoder_thread), made afresh on each stream run (gen)
  uint32_t _gen = ~0u;
  uint64_t _next_seq = 0;
  std::shared_ptr<kp::Combiner> _comb = std::make_shared<kp::Combiner>();
  std::unique_ptr<kp::LineQuality> _lq;
  std::mutex _lq_m; // (the drawing can have a thread of its own, and asks it: decode.cpp, kDrawThread)
  std::atomic<bool> _acquiring{true}; // ... and this, as the decoder last had it
  std::unique_ptr<kp::FrontEnd> _fe;
  std::mutex _fe_m;
  mutable std::mutex _stats_m; // (held for a copy only: _fe_m is held for a whole bank's decoding, and the window asks)
  kp::DecoderStats _stats;     // the decoder's, after its last bank
  double _fs = 0;
  std::atomic<float> _level{-999}; // the stronger antenna's (dBFS, over about 0.5 s: they share the gain)
  double _gain = 0;                 // set_gain's (under _set_m)
  std::atomic<double> _centre{0};
  std::atomic<float> _picture_db{NAN};
  kp::IqBlock _in; // (watching) path A, then both combined
  std::vector<std::complex<float>> _a, _b;
  std::vector<float> _q;
};

} // namespace fpv
