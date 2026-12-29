// SPDX-License-Identifier: GPL-2.0-only
#include "decode.h"

#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <sys/eventfd.h>
#include <sys/resource.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <cmath>
#include <cstdio>
#include <chrono>
#include <cstring>
#include <fstream>

#include <nlohmann/json.hpp>

#include "logger.h"
#include "mt_chip.h"
#include "pci_feed.h"
#include "recorder.h"
#include "sound.h"
#include "stream88xx.h"
#include "stream_cu.h"
#include "unpack.h"
#include "usb_adapters.h"

namespace fpv {

double now_s() {
  timespec ts;
  clock_gettime(CLOCK_REALTIME, &ts);
  return static_cast<double>(ts.tv_sec) + 1e-9 * static_cast<double>(ts.tv_nsec);
}

double boot_s() {
  timespec t{};
  clock_gettime(CLOCK_BOOTTIME, &t);
  return static_cast<double>(t.tv_sec) + 1e-9 * static_cast<double>(t.tv_nsec);
}
double steady_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

const char *raise_priority() {
  sched_param sp{};
  sp.sched_priority = 5;
  if (pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp) == 0)
    return "real-time";
  if (setpriority(PRIO_PROCESS, static_cast<id_t>(gettid()), -10) == 0)
    return "nice -10";
  return "normal";
}

Picture::Picture(int adapters, bool strips, Recorder &rec, Sound &sound)
    : _adapters(adapters), _merge(merge()), _strips(strips), _rec(rec), _sound(sound), _efd(eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK)) {}

// The merge, its pictures into _newest: a whole field, or a strip's rows (with the rows not taken yet since the last
// take, when strips)
kp::FieldMerge Picture::merge() {
  return kp::FieldMerge(_adapters, [this](const kp::Frame &f) { // (under _m: on the thread of the decoder that completed it)
    const size_t size = static_cast<size_t>(f.width) * f.height * 4;
    const bool resized = _newest.px.size() != size || _newest.width != f.width;
    if (resized) { // (a new size, or taken by a swap: the whole picture is new)
      _newest.px.assign(size, 0);
      _newest.width = f.width, _newest.height = f.height;
      _newest.y0 = 0, _newest.y1 = f.height;
      _newest.q.assign(f.height, kp::LineQuality::kNone);
    }
    f.copy_rows(_newest.px.data(), f.y0, f.y1);
    std::copy(_merge.rows().begin() + f.y0, _merge.rows().begin() + f.y1, _newest.q.begin() + f.y0);
    if (!_new || (f.y0 == 0 && f.finished())) // (the first since the last take; a whole field, all of it)
      _newest.t_first = f.times.t_first;
    if (!_new && !resized)
      _newest.y0 = f.y0, _newest.y1 = f.y1;
    _newest.y0 = std::min(_newest.y0, f.y0), _newest.y1 = std::max(_newest.y1, f.y1);
    _newest.t_last = f.times.t_last;
    _newest.t_decoded = now_s();
    _newest.seq = ++_seq;
    if (f.y0 == 0) { // (a moment's time is that of the first adapter's field of it: one of _sides, to the bit)
      _field++;
      _upper = std::find_if(_sides.begin(), _sides.end() - 1, [&](const Side &s) { return s.t == f.times.t_first; })->upper;
    }
    _newest.field = _field, _newest.done = f.y1, _newest.upper = _upper;
    _new = true;
    if (f.finished()) { // each adapter's share: a moving mean, about the last half second's fields (a 0.25 s time constant)
      const auto s = _merge.shares();
      _shares.resize(s.size(), 1.f / static_cast<float>(s.size()));
      for (size_t i = 0; i < s.size(); i++)
        _shares[i] += 0.08f * (s[i] - _shares[i]);
      const auto best = static_cast<size_t>(std::max_element(_shares.begin(), _shares.end()) - _shares.begin());
      if (_shares[best] > _shares[_best] + 0.3f) // (clearly: each change is heard)
        _best = static_cast<int>(best);
    }
    const uint64_t one = 1;
    [[maybe_unused]] auto r = write(_efd, &one, sizeof one);
    // Recorded: a copy, strip by strip. (Whoever takes the new lines waits for it: all of it after the last ones held those up)
    if (!_rec.on()) {
      _rec_px.clear();
      return;
    }
    const size_t stride = static_cast<size_t>(f.width) * 4;
    if (f.y0 == 0)
      _rec_px.clear(), _rec_px.reserve(size);
    if (_rec_px.size() == f.y0 * stride) // (else it was switched on within this field: from the next one)
      _rec_px.insert(_rec_px.end(), _newest.px.begin() + static_cast<ptrdiff_t>(f.y0 * stride), _newest.px.begin() + static_cast<ptrdiff_t>(f.y1 * stride));
    if (f.finished() && _rec_px.size() == size)
      _rec.picture(std::move(_rec_px), _newest.width, _newest.height, f.times.t_last), _rec_px = {};
  });
}

Picture::~Picture() { close(_efd); }

void Picture::sound(const int16_t *s, size_t n, bool silent, double t, double carrier) {
  if (!silent)
    _heard = now_s(), _carrier = carrier;
  _sound.samples(s, n, silent);
  _rec.samples(s, n, t);
}

void Picture::field(int i, const kp::Frame &f, std::span<const float> q, bool upper) {
  std::lock_guard<std::mutex> l(_m);
  if (!_strips) // (a whole field that crossed a switch to strips: left out)
    note_side(f, upper), _merge.field(i, f, q);
}

void Picture::none(int i, double t) {
  std::lock_guard<std::mutex> l(_m);
  _merge.none(i, t);
}

void Picture::leave(int i) {
  std::lock_guard<std::mutex> l(_m);
  _merge.leave(i);
}

void Picture::set_strips(bool on) {
  std::lock_guard<std::mutex> l(_m);
  _strips = on;
  _new = false;
  _merge = merge(); // (a merge takes whole fields or strips, not both)
}

std::vector<float> Picture::shares() {
  std::lock_guard<std::mutex> l(_m);
  return _shares;
}

void Picture::strip(int i, const kp::Frame &f, std::span<const float> q, bool upper) {
  std::lock_guard<std::mutex> l(_m);
  if (_strips)
    note_side(f, upper), _merge.strip(i, f, q);
}

bool Picture::take(Field &into) {
  uint64_t n;
  [[maybe_unused]] auto r = read(_efd, &n, sizeof n);
  std::lock_guard<std::mutex> l(_m);
  if (!_new)
    return false;
  if (_strips) { // (the picture stays here: its new rows are copied)
    const size_t stride = static_cast<size_t>(_newest.width) * 4;
    into.px.resize(_newest.px.size());
    std::memcpy(into.px.data() + _newest.y0 * stride, _newest.px.data() + _newest.y0 * stride, (_newest.y1 - _newest.y0) * stride);
    into.width = _newest.width, into.height = _newest.height, into.y0 = _newest.y0, into.y1 = _newest.y1;
    into.t_first = _newest.t_first, into.t_last = _newest.t_last, into.t_decoded = _newest.t_decoded, into.seq = _newest.seq;
    into.q = _newest.q;
    into.field = _newest.field, into.done = _newest.done, into.upper = _newest.upper;
  } else {
    std::swap(into, _newest);
  }
  _new = false;
  return true;
}

Adapter::Adapter(int index, uint16_t pid, const Plugged *at, double freq_hz, bool agc, double gain_db, const kp::PictureOpts &opts,
                 Picture &pic)
    : _i(index), _freq(freq_hz), _pic(pic), _rx(std::make_shared<Logger>()) {
  _opts = opts;
  _pid = pid, _mt = wsdr::mt_pid(pid), _bu = pid == wsdr::kPid8812bu;
  _rs.freq = freq_hz > 0 ? freq_hz : 5806e6;
  _rs.rate_sel = 1; // 40 MS/s, 40 MHz channel (an MT7922's or MT7921's: both chains)
  _rs.wide = true;
  _rs.agc = agc && _mt && !at; // (an MT7921AU's: steer_gain, as an 8812BU's)
  _rs.gain_db = _gain = gain_db;
  if (freq_hz <= 0)
    _mode = Mode::Park;
  if (at)
    _rx.open(pid, _rs, at->bus, at->port);
  else
    _rx.open(pid, _rs);
  _caps = _rx.caps();
  apply();
  _thread = std::thread([this] { run(); });
  _decoder_thread = std::thread([this] { decoder(); });
  _rx.start([this](const uint8_t *bank, size_t bytes, const wsdr::BankMeta &m) { push(bank, bytes, m); });
}

Adapter::Adapter(int index, uint16_t pid, double freq_hz, double gain_db, const kp::PictureOpts &opts, Picture &pic)
    : _i(index), _freq(freq_hz), _pic(pic), _rx(std::make_shared<Logger>()) {
  _opts = opts;
  _pid = pid, _mt = wsdr::mt_pid(pid), _bu = !_mt, _away = true;
  _caps.gain_max = _mt ? wsdr::mt_chip(pid).gain_max() : wsdr::Receiver::gain_max(false), _caps.min_rate_sel = 1; // (at USB 3)
  _rs.freq = freq_hz > 0 ? freq_hz : 5806e6;
  _rs.rate_sel = 1, _rs.wide = true, _rs.agc = false; // (as above)
  _rs.gain_db = _gain = gain_db;
  if (freq_hz <= 0)
    _mode = Mode::Park;
  _thread = std::thread([this] { run(); });
  _decoder_thread = std::thread([this] { decoder(); });
}

Adapter::Adapter(int index, const std::string &path, double freq_hz, const kp::PictureOpts &opts, Picture &pic, double start,
                 double base, double span)
    : _i(index), _freq(freq_hz), _pic(pic), _rx(std::make_shared<Logger>()) {
  _replaying = true;
  _opts = opts;
  _thread = std::thread([this] { run(); });
  _decoder_thread = std::thread([this] { decoder(); });
  _player = std::thread([this, path, start, base, span] { replay(path, start, base, span); });
}

Adapter::Adapter(int index, PciFeed &feed, double gain_db, const kp::PictureOpts &opts, Picture &pic, bool card)
    : _i(index), _freq(0), _pic(pic), _rx(std::make_shared<Logger>()) {
  _feed = &feed, _bind = card;
  _opts = opts;
  _rs.freq = feed.want_hz;
  _caps.gain_max = wsdr::Receiver::gain_max(true), _caps.chip = "PCIe card";
  _rs.gain_db = _gain = std::min(gain_db, _caps.gain_max);
  _caps.min_rate_sel = 1; // (continuous)
  _mode = Mode::Park;
  _thread = std::thread([this] { run(); });
  _decoder_thread = std::thread([this] { decoder(); });
  _player = std::thread([this] { read_feed(); });
}

Adapter::Adapter(int index, PciFeed &feed, std::shared_ptr<BankSink> from, double gain_db, const kp::PictureOpts &opts, Picture &pic)
    : _from(std::move(from)), _i(index), _freq(0), _pic(pic), _rx(std::make_shared<Logger>()) {
  _feed = &feed;
  _opts = opts;
  _rs.freq = feed.want_hz;
  _caps.gain_max = wsdr::Receiver::gain_max(true), _caps.chip = "PCIe card";
  _rs.gain_db = _gain = std::min(gain_db, _caps.gain_max);
  _caps.min_rate_sel = 1; // (continuous)
  _mode = Mode::Park;
  _thread = std::thread([this] { run(); });
  _decoder_thread = std::thread([this] { decoder(); });
  std::lock_guard<std::mutex> l(_from->m);
  _from->to = this;
}

namespace {
struct RecBank { // wsdr-studio's .banks record
  uint64_t seq;
  double t;
  uint32_t gen;
  float gain;
  uint32_t flags, r;
};
std::vector<RecBank> read_banks(const std::string &path) {
  std::vector<RecBank> v;
  if (FILE *f = std::fopen((path + ".banks").c_str(), "rb")) {
    RecBank x;
    while (std::fread(&x, sizeof x, 1, f) == 1)
      v.push_back(x);
    std::fclose(f);
  }
  return v;
}
// (PREFIX.json's "hw": "RTL8822B", of wsdr-studio "RTL8812BU (RTL8822B)"; its "chip" is the sample format's)
bool from_bu(const std::string &path) {
  std::ifstream f(path + ".json");
  const auto j = nlohmann::json::parse(f, nullptr, false);
  return j.is_object() && j.contains("hw") && j["hw"].is_string() && j["hw"].get<std::string>().find("RTL8822B") != std::string::npos;
}
// The recording's centre (PREFIX.json; without one 5805 MHz, where the first were taken)
double centre_of(const std::string &path) {
  std::ifstream f(path + ".json");
  const auto j = nlohmann::json::parse(f, nullptr, false);
  for (const char *key : {"hw_centre_hz", "centre_hz"})
    if (j.is_object() && j.contains(key) && j[key].is_number())
      return j[key];
  return 5805e6;
}
} // namespace

double Adapter::first_time(const std::string &path) {
  const std::vector<RecBank> b = read_banks(path);
  return b.empty() ? 0 : b.front().t;
}

double Adapter::last_time(const std::string &path) {
  const std::vector<RecBank> b = read_banks(path);
  return b.empty() ? 0 : b.back().t + 8192 / 40e6;
}

void Adapter::replay(std::string path, double start, double base, double span) {
  const std::vector<RecBank> banks = read_banks(path);
  const int fd = open((path + ".u64").c_str(), O_RDONLY);
  if (fd < 0) {
    std::perror(path.c_str());
    return;
  }
  struct stat st;
  fstat(fd, &st);
  const size_t words = static_cast<size_t>(st.st_size) / 8, per = 8192;
  void *map = words >= per ? mmap(nullptr, static_cast<size_t>(st.st_size), PROT_READ, MAP_PRIVATE, fd, 0) : MAP_FAILED;
  close(fd);
  if (banks.empty() || map == MAP_FAILED || span <= 0) { // (nothing to play: one bank at least, the recordings' common span)
    std::fprintf(stderr, "%s: nothing to play\n", path.c_str());
    return;
  }
  const auto *w = static_cast<const uint8_t *>(map);
  madvise(const_cast<uint8_t *>(w), static_cast<size_t>(st.st_size), MADV_SEQUENTIAL);
  wsdr::BankMeta m;
  m.fs = 40e6;
  m.centre_hz = centre_of(path);
  m.paths = 2;
  _bu = from_bu(path); // (before its first bank)
  // Round and round over [base, base + span) (what all the recordings played together have), each time a new stream
  // run (gen), as after an adapter's restart
  for (uint32_t loop = 0;; loop++) {
   m.gen = loop + 1;
   for (size_t k = 0; k < banks.size() && (k + 1) * per <= words; k++) {
    { // (a bank is pushed once its last sample would have been taken)
      std::lock_guard<std::mutex> l(_m);
      if (_stop) {
        munmap(const_cast<uint8_t *>(w), static_cast<size_t>(st.st_size));
        return;
      }
    }
    if (banks[k].t < base || banks[k].t + static_cast<double>(per) / m.fs > base + span)
      continue;
    const double due = start + loop * span + (banks[k].t - base) + static_cast<double>(per) / m.fs;
    while (now_s() < due)
      std::this_thread::sleep_for(std::chrono::microseconds(static_cast<long>(std::max(1.0, 1e6 * (due - now_s()) - 50))));
    m.seq = k;
    m.t_utc = due - static_cast<double>(per) / m.fs;
    push(w + k * per * 8, per * 8, m);
   }
  }
}

// The feed's banks as they come, each looked at again after it was copied: not written over meanwhile
void Adapter::read_feed() {
  raise_priority();
  uint64_t at = _feed->put.load(std::memory_order_acquire), moved = 0, gen = 0;
  double centre = 0, fs = PciFeed::kFs;
  for (;;) {
    {
      std::lock_guard<std::mutex> l(_m);
      if (_stop)
        return;
    }
    const uint64_t put = _feed->put.load(std::memory_order_acquire);
    if (put == at) {
      feed_wait(*_feed, at);
      continue;
    }
    const PciFeed::Meta x = _feed->meta[at % PciFeed::kBanks];
    wsdr::BankMeta m;
    m.centre_hz = x.centre_hz, m.paths = 2, m.seq = x.seq, m.gen = static_cast<uint32_t>(x.gen), m.t_utc = x.t_utc;
    if (x.gen != gen)
      gen = x.gen, centre = x.centre_hz, fs = PciFeed::fs(centre);
    m.fs = fs;
    // The synthesizer's moves in it, or since the last one: where the last of them went, and when (one a bank, but after a hole)
    m.centre_hz = centre, m.chip_us = static_cast<uint32_t>(static_cast<uint64_t>(x.t_utc * 1e6)) | 1u;
    const uint64_t moves = _feed->moved.load(std::memory_order_acquire);
    for (moved = std::max(moved, moves - std::min<uint64_t>(moves, PciFeed::kMoves)); moved < moves; moved++) {
      const PciFeed::Move v = _feed->done[moved % PciFeed::kMoves];
      if (v.gen > gen || (v.gen == gen && v.t_utc >= x.t_utc + PciFeed::kBytes / 8 / fs))
        break;
      if (v.gen == gen)
        centre = m.hop_hz = v.hz, m.hop_at = static_cast<size_t>(std::max(0.0, v.t_utc - x.t_utc) * fs);
    }
    if (!bank(_feed->data[at % PciFeed::kBanks], PciFeed::kBytes, m, [&] {
          std::atomic_thread_fence(std::memory_order_acquire);
          return _feed->put.load(std::memory_order_relaxed) - at <= PciFeed::kBanks - 2;
        })) // (the decoder sees the hole in seq)
      _lost++;
    at++;
  }
}

std::unique_ptr<Adapter::Bank> Adapter::spare() {
  std::lock_guard<std::mutex> l(_m);
  if (_queue.size() >= 1024) { // (200 ms behind at 40 MS/s: the oldest goes, the decoder is told)
    _spare.push_back(std::move(_queue.front()));
    _queue.pop_front();
    _lost++;
  }
  if (_spare.empty())
    return std::make_unique<Bank>();
  std::unique_ptr<Bank> b = std::move(_spare.back());
  _spare.pop_back();
  return b;
}

void Adapter::give(std::unique_ptr<Bank> b, bool whole) {
  {
    std::lock_guard<std::mutex> l(_m);
    (whole ? _queue : _spare).push_back(std::move(b));
  }
  if (whole)
    _cv.notify_one();
}

Adapter::~Adapter() {
  if (_from) { // (no bank() from here on)
    std::lock_guard<std::mutex> l(_from->m);
    if (_from->to == this)
      _from->to = nullptr;
  }
  _rx.stop(); // (one never opened: nothing)
  {
    std::lock_guard<std::mutex> l(_m);
    _stop = true;
  }
  _cv.notify_one();
  if (_player.joinable())
    _player.join();
  _thread.join();
  {
    std::lock_guard<std::mutex> l(_jm); // (decoder() reads _stop under _jm; nothing else runs now)
    _stop = true;
  }
  _jcv.notify_one();
  _decoder_thread.join();
  _rx.close();
}

std::string Adapter::describe() const {
  if (_replaying)
    return "recording";
  std::lock_guard<std::mutex> l(_set_m);
  const wsdr::RxCaps &c = _caps;
  if (_feed || (_mt && _rs.agc))
    return c.chip;
  if (_mt)
    return std::string(model()) + ", " + std::to_string(c.paths) + " antennas";
  return std::string(c.cu ? "8812CU " : "8812BU ") + c.mac.substr(c.mac.size() > 5 ? c.mac.size() - 5 : 0) + ", " + std::to_string(c.paths) + " antennas";
}

kp::DecoderStats Adapter::stats() const {
  std::lock_guard<std::mutex> l(_stats_m);
  return _stats;
}

void Adapter::note_stats(const kp::DecoderStats &s) {
  std::lock_guard<std::mutex> l(_stats_m);
  _stats = s;
}

void Adapter::note_picture() {
  _sorted.clear();
  for (float x : _q)
    if (x > 0 && x < kp::LineQuality::kNone)
      _sorted.push_back(x);
  if (_sorted.empty()) {
    _picture_db = NAN;
    return;
  }
  std::nth_element(_sorted.begin(), _sorted.begin() + _sorted.size() / 2, _sorted.end());
  _picture_db = -10.f * std::log10(_sorted[_sorted.size() / 2]);
}

uint64_t Adapter::lost_banks() const { return _lost + _rx.status().drops; }

bool Adapter::lost() const {
  const wsdr::RxStatus s = _rx.status(); // (never opened, for a recording or a feed: fine. Error without gave_up: a retune it tries again by itself)
  return _away || s.state == wsdr::RxState::Lost || s.gave_up != wsdr::RxGaveUp::None;
}

void Adapter::let_go() {
  {
    std::lock_guard<std::mutex> l(_set_m);
    _away = true;
  }
  _rx.close();
}

// (its threads idle meanwhile: no banks; the new stream is a new run, so the decoder is made anew)
void Adapter::reopen(const Plugged &at) { reopen(_pid, at.bus, at.port); }
void Adapter::reopen() { reopen(_caps.pid, -1, ""); }

void Adapter::reopen(uint16_t pid, int bus, const std::string &port) {
  let_go();
  _lost += _rx.status().drops; // (open() counts anew)
  wsdr::RxSettings rs;
  {
    std::lock_guard<std::mutex> l(_set_m);
    rs = _rs;
  }
  _rx.open(pid, rs, bus, port);
  std::lock_guard<std::mutex> l(_set_m);
  _caps = _rx.caps();
  _rx.set(for_chip()); // (as set meanwhile)
  _rx.start([this](const uint8_t *bank, size_t bytes, const wsdr::BankMeta &m) { push(bank, bytes, m); });
  _away = false;
}

int Adapter::gain_max() const {
  std::lock_guard<std::mutex> l(_set_m);
  return static_cast<int>(_caps.gain_max);
}

std::string Adapter::status() const {
  const wsdr::RxStatus s = _rx.status();
  char b[192];
  const int g = gain_now();
  const std::string gain = g < 0 ? "chip AGC" : std::to_string(g) + " dB";
  std::snprintf(b, sizeof b, "state %d, %llu banks, %llu restarts, level %.1f dBFS, gain %s, centre %.1f MHz", static_cast<int>(s.state),
                static_cast<unsigned long long>(_feed ? _feed->put.load() : s.banks), static_cast<unsigned long long>(s.restarts), _level.load(), gain.c_str(),
                _centre.load() / 1e6);
  return b;
}

// (under _set_m) the settings as the chip gets them: to watch a channel, a chip is tuned 4 to 8 MHz beside it (its grid is
// 5 MHz), as it disturbs what is near its own centre. Above it; a MediaTek card below: above, more of the top channels are in
// its 6 GHz band, or past an MT7921's end. Not at USB 2: too narrow a stream. A PCIe card 3 to 7 MHz: its stream is 20 MHz wide
wsdr::RxSettings Adapter::for_chip() const {
  wsdr::RxSettings s = _rs;
  s.folds = _mode == Mode::Elrs && _folds;
  s.agc |= _mt && _mode == Mode::Elrs; // (an MT7921AU's too: the gain set is the picture's)
  if (s.folds) // (the picture's may be low for a strong transmitter near by. Folded, an 8822C hears nothing at 10 dB; MEASURED only at 20)
    s.gain_db = std::max(s.gain_db, 20.0);
  s.rest_us = _mode == Mode::Elrs ? 1000 : 0; // (not for a picture: it would be so much later)
  s.hops = _mode == Mode::Elrs && goes_along() ? const_cast<wsdr::LiveHops *>(&_orders) : nullptr;
  if (_mode == Mode::Watch && _mt)
    s.freq = std::floor((s.freq - 4e6) / 5e6) * 5e6;
  else if (_mode == Mode::Watch && _caps.min_rate_sel <= 1)
    s.freq = std::ceil((s.freq + (_feed ? 3e6 : 4e6)) / 5e6) * 5e6;
  return s;
}

void Adapter::apply() {
  const wsdr::RxSettings s = for_chip();
  if (_feed)
    _feed->want_hz = s.freq, _feed->want_igi = wsdr::Receiver::igi_for(s.gain_db, true);
  else if (!_replaying && !_away)
    _rx.set(s);
}

void Adapter::retune(double hz, int rate_sel) {
  std::lock_guard<std::mutex> l(_set_m);
  _rs.freq = hz;
  _rs.rate_sel = rate_sel;
  if (_mode != Mode::Watch) // (a scan's or ExpressLRS's: set_gain's, not the picture's steered one)
    _rs.gain_db = _gain;
  apply();
}

// (a mode is set under _scan_m: a scan's step then sees that it was ended, and neither retunes nor parks)
void Adapter::set_mode(Mode m) {
  std::lock_guard<std::mutex> l(_scan_m);
  _scan_req = false;
  _mode = m;
}

void Adapter::tune(double hz) {
  _freq = hz;
  set_mode(Mode::Watch);
  retune(hz);
  _redo = true;
}

void Adapter::set_gain(double db) {
  std::lock_guard<std::mutex> l(_set_m);
  if (_rs.agc)
    return;
  _rs.gain_db = _gain = std::min(db, _caps.gain_max);
  apply();
}

int Adapter::gain_now() const {
  std::lock_guard<std::mutex> l(_set_m);
  return _rs.agc ? -1 : static_cast<int>(std::lround(_rs.gain_db));
}

void Adapter::steer_gain() {
  std::lock_guard<std::mutex> l(_set_m);
  const float lv = _level;
  if (_replaying || _rs.agc || lost() || _mode != Mode::Watch || lv < -150 || (lv >= -22 && lv <= -7)) // (-150: no level yet)
    return;
  // (saturated, above -5 dBFS, the level says too little: 20 dB down)
  const double g = std::clamp(_rs.gain_db - (lv > -5 ? 20 : std::round(lv + 12)), 0.0, _caps.gain_max);
  if (g != _rs.gain_db) {
    _rs.gain_db = g;
    apply();
  }
}

void Adapter::set_picture(const kp::PictureOpts &o) {
  {
    std::lock_guard<std::mutex> l(_set_m);
    _opts = o;
  }
  _redo = true;
}

void Adapter::park() { set_mode(Mode::Park); }

void Adapter::listen_elrs(ElrsLinks *to, int rate_sel) {
  _elrs = to;
  _es_fresh = true;
  set_mode(Mode::Elrs);
  bool along;
  int sel;
  {
    std::lock_guard<std::mutex> l(_set_m);
    _folds = rate_sel == 0 && (!_feed || _bind) && !_replaying;
    along = goes_along() && rate_sel > 0;
    sel = !_mt ? 4 : _caps.folds20 ? 2 : 0;
    _elrs_fs = wsdr::Receiver::rate_of(sel);
  }
  if (_folds)
    retune(kFoldHz, sel);
  else if (!along)
    retune(kElrsHz);
  else
    retune(ElrsWindow::step_mhz(ElrsWindow::home(_feed ? PciFeed::kFs : 80e6 / (1 << rate_sel))) * 1e6, rate_sel);
}

bool Adapter::too_slow_for_elrs() const {
  std::lock_guard<std::mutex> l(_set_m);
  wsdr::RxSettings s;
  s.folds = true;
  return !_mt && !_feed && !_replaying && _caps.fastest(s) > 4;
}

void Adapter::unpack_a(const Bank &b) {
  const size_t n = b.bytes / 8;
  _a.resize(n);
  for (size_t k = 0; k < n; k++) {
    uint64_t w;
    std::memcpy(&w, b.data.data() + 8 * k, 8);
    _a[k] = {static_cast<float>(wsdr::la_i(w)), static_cast<float>(wsdr::la_q(w))};
  }
}

// A bank while listening for ExpressLRS: those of the retune to the band, path A, to the scanner (afresh on a
// new run; a bank missed: a gap, no burst spans it); its packets to the links
void Adapter::elrs_bank(const Bank &b) {
  const wsdr::BankMeta &m = b.meta;
  ElrsLinks *links = _elrs;
  if (!links || std::abs(m.centre_hz - kElrsHz) > 40e6) // (the chip's channel nearest: 2437 or 2442 MHz on an 8812BU; or where it went along with a link)
    return;
  _centre = m.centre_hz;
  if (_folds && m.fs != _elrs_fs)
    return void(_es_fresh = true); // (from before the retune)
  const bool shifts = _folds && m.fs == kFoldFs; // (all folded; else the slot reader takes the bank's words as they are, the Scanner a part of them)
  const auto each = static_cast<size_t>(_folds && !shifts ? m.fs / ElrsSlots::scan_fs(m.fs) : 1);
  if (!_es)
    _es = std::make_unique<studio::elrs::Scanner>();
  if (_es_fresh.exchange(false) || m.gen != _es_gen) {
    const double centre = shifts ? ElrsSlots::kCentre : m.centre_hz;
    _es->reset(m.fs / static_cast<double>(each), centre), _turn = 0;
    if (_folds)
      _slots.reset(m.fs, centre);
    _es_gen = m.gen;
    _window.reset(m.fs, static_cast<int>(std::lround((m.centre_hz / 1e6 - 2407) / 5)));
    _to_move.clear(), links->followed = -1, _chip_us = m.chip_us;
  } else if (m.seq != _es_next) {
    const uint64_t lost = m.seq > _es_next ? (m.seq - _es_next) * (b.bytes / 8) : 0;
    _es->gap(lost / each);
    if (_folds)
      _slots.gap(lost);
    _turn = static_cast<unsigned>((_turn + lost) % 10);
  }
  _es_next = m.seq + 1;
  const size_t n = b.bytes / 8;
  const uint64_t *w = reinterpret_cast<const uint64_t *>(b.data.data());
  const bool both = m.paths > 1;
  _a.resize(n / each), _b.resize(both ? _a.size() : 0);
  for (size_t k = 0; k < _a.size(); k++)
    _a[k] = {static_cast<float>(wsdr::la_i(w[each * k])), static_cast<float>(wsdr::la_q(w[each * k]))};
  for (size_t k = 0; k < _b.size(); k++)
    _b[k] = {static_cast<float>(wsdr::la_i(w[each * k] >> 24)), static_cast<float>(wsdr::la_q(w[each * k] >> 24))};
  const double t_end = m.t_utc + static_cast<double>(n) / m.fs;
  _pk.clear();
  if (_folds) {
    static const auto turns = [] {
      std::array<std::complex<float>, 10> t;
      for (size_t k = 0; k < t.size(); k++)
        t[k] = std::complex<float>(std::polar(1.0, 2 * M_PI * static_cast<double>(k) * ElrsSlots::kShift / kFoldFs));
      return t;
    }();
    for (size_t k = 0; shifts && k < _a.size(); k++, _turn = _turn == 9 ? 0 : _turn + 1)
      _a[k] *= turns[_turn], _b[k] *= turns[_turn];
    _es->feed(_a.data(), _a.size(), t_end, t_end, _pk, both ? _b.data() : nullptr);
    if (shifts)
      _slots.feed(_a.data(), _b.data(), n, t_end, t_end, _pk, links->wanted);
    else
      _slots.feed(w, both, n, t_end, t_end, _pk, links->wanted);
    links->followed = _slots.follows();
    links->add(_pk, t_end, studio::elrs::kChannels, _es->unread());
    return;
  }
  _chip_us += static_cast<uint32_t>(m.chip_us - static_cast<uint32_t>(_chip_us));
  if (m.hop_hz > 0)
    _es->move(m.hop_at, m.hop_hz);
  const double chip_end = static_cast<double>(_chip_us) * 1e-6 + static_cast<double>(_a.size()) / m.fs;
  const bool along = goes_along() && m.chip_us;
  _es->feed(_a.data(), _a.size(), along ? chip_end : t_end, t_end, _pk, m.paths > 1 ? _b.data() : nullptr);
  if (along) {
    _to_move.clear();
    _window.packets(_pk, links->wanted, chip_end), _window.plan(chip_end, _to_move);
    if (_feed) { // (its clock is this computer's)
      uint64_t k = _feed->asked.load(std::memory_order_relaxed);
      for (const ElrsWindow::Move &v : _to_move)
        _feed->ask[k++ % PciFeed::kMoves] = {t_end + (v.t - chip_end), ElrsWindow::step_mhz(v.step) * 1e6, m.gen};
      _feed->asked.store(k, std::memory_order_release);
    } else if (!_to_move.empty()) {
      std::lock_guard<std::mutex> l(_orders.m);
      for (const ElrsWindow::Move &v : _to_move)
        _orders.q.push_back({static_cast<uint32_t>(static_cast<uint64_t>(v.t * 1e6)), static_cast<uint8_t>(v.step)});
    }
    links->followed = _window.follows() ? _window.link() : -1;
  }
  links->add(_pk, t_end, _es->channels(), _es->unread());
}

void Adapter::scan() {
  std::lock_guard<std::mutex> l(_scan_m);
  _scan_st = {};
  _scan_req = true;
}

Adapter::ScanState Adapter::scan_state() const {
  std::lock_guard<std::mutex> l(_scan_m);
  return _scan_st;
}

// (under _scan_m) the scan's next step: its retune, or the end (parked; a recording does not retune: nothing found)
void Adapter::next_step(const wsdr::BankMeta &now) {
  double hz = _scanner.next();
  if (_mt) // (the plan's last step is past its end, 5945 MHz: no bank would come. From there it still sees E8 whole)
    hz = std::min(hz, wsdr::mt_chip(_pid).bands.back().hi * 1e6);
  _scan_st.step = _scanner.step(), _scan_st.steps = _scanner.steps();
  _scan_st.found = _scanner.found();
  if (hz <= 0 || _replaying) {
    _scan_st.done = true;
    _mode = Mode::Park;
    return;
  }
  _scan_cfg = now.cfg;
  _scan_hw = std::round(hz / 5e6) * 5e6;
  _scan_same = std::abs(now.centre_hz - _scan_hw) < 1e3;
  retune(hz);
}

// A bank while scanning: the step's own (its retune's settings generation, past the one before), path A, to the
// Scanner; its step taken, the next (unless the scan was ended meanwhile: tune, park)
void Adapter::scan_bank(const Bank &b) {
  if (std::abs(b.meta.centre_hz - _scan_hw) >= 1e3 || (b.meta.cfg == _scan_cfg && !_scan_same))
    return;
  unpack_a(b);
  if (!_scanner.take(_a.data(), _a.size(), b.meta.seq, b.meta.centre_hz))
    return;
  std::lock_guard<std::mutex> l(_scan_m);
  if (_mode == Mode::Scan)
    next_step(b.meta);
}

void Adapter::run() {
  raise_priority();
  if (_bind)
    bind_to_core(false);
  for (;;) {
    std::unique_ptr<Bank> b;
    {
      std::unique_lock<std::mutex> l(_m);
      _cv.wait(l, [&] { return _stop || !_queue.empty(); });
      if (_stop)
        return;
      b = std::move(_queue.front());
      _queue.pop_front();
    }
    if (_scan_req) { // a scan begins: its first step
      std::lock_guard<std::mutex> l(_scan_m);
      if (_scan_req) {
        _scan_req = false;
        _scanner.start();
        _mode = Mode::Scan;
        next_step(b->meta);
      }
    }
    const Mode mode = _mode;
    // (not at USB 2, too slow for video, nor a MediaTek card's last banks of ExpressLRS, 80 or 20 MS/s: no decoder takes them)
    if (mode == Mode::Watch && (b->meta.fs == 40e6 || (b->meta.fs == 20e6 && !_mt))) {
      decode(*b);
    } else {
      if (mode == Mode::Watch && _fe) {
        drain();
        std::lock_guard<std::mutex> l(_fe_m);
        _fe.reset();
        note_stats({});
        _level = -999, _picture_db = NAN;
      }
      if (mode == Mode::Scan)
        scan_bank(*b);
      else if (mode == Mode::Elrs)
        elrs_bank(*b);
      // (not decoding: the merge is not to wait for this adapter)
      _pic.none(_i, b->meta.t_utc + static_cast<double>(b->bytes / 8) / b->meta.fs);
    }
    std::lock_guard<std::mutex> l(_m);
    _spare.push_back(std::move(b));
  }
}

void Adapter::decode(const Bank &b) {
  const wsdr::BankMeta &m = b.meta;
  const size_t n = b.bytes / 8;
  {
    std::lock_guard<std::mutex> l(_jm);
    if (_jobs.size() > 512) { // (_decoder 100 ms behind: this bank goes, and the next one finds it missing)
      _lost++;
      return;
    }
  }
  kp::StreamCut cut;
  // a new stream run, or new settings: a new decoder (the antennas' lag, once measured, is kept)
  if (const bool redo = _redo.exchange(false); m.gen != _gen || !_fe || redo) {
    drain();
    kp::PictureOpts opts;
    {
      std::lock_guard<std::mutex> l(_set_m);
      opts = _opts;
    }
    opts.strips = _pic.strips();
    std::lock_guard<std::mutex> l(_fe_m);
    _follow = opts.follow_carrier, _locked = 1;
    if (m.gen != _gen)
      _comb->new_adapter(); // (maybe: reopen())
    _gen = m.gen;
    _fs = m.fs;
    // (the carrier within the stream: a bank from before a retune can have it far outside, and the weights come out NaN)
    const double clock_hz = _bu ? kp::AdapterLines::clock_from(m.centre_hz) : 0;
    _comb->reset(kp::Combiner::Stream{_fs, std::clamp(_freq - m.centre_hz, -_fs / 2, _fs / 2), clock_hz});
    // (with the comb filter a PAL line is drawn two lines later)
    _lq = std::make_unique<kp::LineQuality>(_fs, kp::LineQuality::kLag + (opts.comb ? 2 * kp::LineQuality::kLine : 0));
    _fe = std::make_unique<kp::FrontEnd>(
        _fs, _freq - m.centre_hz,
        [this](const kp::Frame &f) { // (to the merge: in strips, also with one adapter, or whole fields)
          const bool strips = _pic.strips();
          if (f.times.t_first <= 0 || f.y1 <= f.y0 || _fe->stats().acquiring || (!strips && !f.finished()))
            return;
          _q.resize(f.height, kp::LineQuality::kNone);
          _lq->rows(f, _q);
          if (f.finished())
            note_picture();
          const bool upper = _fe->stats().field == 1; // (a field's last lines go out before the next begins)
          strips ? _pic.strip(_i, f, _q, upper) : _pic.field(_i, f, _q, upper);
        },
        kp::DecoderOpts{.clock_hz = clock_hz}, opts);
    note_stats(_fe->stats());
    _next_seq = m.seq;
  } else if (m.seq != _next_seq) { // banks lost in between
    cut.lost = _fe->outputs((m.seq - _next_seq) * n); // (over a long hole it joins the stream: StreamCut::torn)
    _comb->cut();
  }
  _next_seq = m.seq + 1;
  std::vector<kp::cf> &a = _in.as_floats(n);
  _b.resize(n);
  unpack(b.data.data(), n, a.data(), _b.data());
  {
    double pa = 0, pb = 0;
    for (size_t k = 0; k < n; k += 16)
      pa += std::norm(a[k]), pb += m.paths > 1 ? std::norm(_b[k]) : 0;
    const double p = std::max(pa, pb) / static_cast<double>((n + 15) / 16);
    const float lv = static_cast<float>(10 * std::log10(std::max(p, 1e-9) / (2048.0 * 2048.0)));
    const float w = static_cast<float>(static_cast<double>(n) / _fs / 0.512); // (half a second)
    _level = _level < -900 ? lv : _level * (1 - w) + lv * w;
    _centre = m.centre_hz;
  }
  if (m.paths > 1) { // (it takes the adapter's lines off each antenna: not to be looked for again in their sum)
    _comb->process(a.data(), _b.data(), n);
    _in.adapter_lines = false;
  }
  std::unique_ptr<Job> j;
  {
    std::lock_guard<std::mutex> l(_jm);
    if (!_jspare.empty()) {
      j = std::move(_jspare.back());
      _jspare.pop_back();
    }
  }
  if (!j)
    j = std::make_unique<Job>();
  _fe->demod(_in, j->d, cut);
  j->a.swap(a); // (demod() has read them; the next bank is written over all of what is there now)
  j->d.t_end = m.t_utc + static_cast<double>(n) / _fs; // the capture time of the bank's last sample
  // The sound, and the Sound filter after it, on this thread. MEASURED on a Steam Deck: with the filter on _decoder its own
  // card's strips came late (6 to 8 % over 5 ms, under 1 % so); on a weak signal, where this thread has the most to do,
  // an 8812BU's runs differed as much among themselves as between the two
  if (!_from && _pic.sound_from(_i)) { // (the discriminator's output: 20 MS/s, of 40 or 20; before the Sound filter takes it out)
    _fm.skip(j->d.cut.lost);
    _fm.feed(j->d.d.data(), j->d.d.size(), [&](const auto &block, bool silent) { _pic.sound(block.data(), block.size(), silent, j->d.t_end, _fm.carrier()); });
  }
  // (not while the demodulator follows a weak signal's carrier, which gives d.noisy: this thread has the most to do then,
  // and the stripes are gone from the picture long before)
  if (!_from && _pic.sound_trap() && j->d.noisy.empty())
    _trap.tune(_pic.sound_carrier()), _trap.run(j->d.d.data(), j->d.d.size());
  {
    std::lock_guard<std::mutex> l(_jm);
    _jobs.push_back(std::move(j));
  }
  _jcv.notify_one();
}

void Adapter::drain() {
  std::unique_lock<std::mutex> l(_jm);
  _jdone.wait(l, [&] { return _jobs.empty() && !_jbusy; });
}

void Adapter::decoder() {
  raise_priority();
  if (_bind)
    bind_to_core(false);
  for (;;) {
    std::unique_ptr<Job> j;
    {
      std::unique_lock<std::mutex> l(_jm);
      _jcv.wait(l, [&] { return _stop || !_jobs.empty(); });
      if (_stop && _jobs.empty())
        return;
      j = std::move(_jobs.front());
      _jobs.pop_front();
      _jbusy = true;
    }
    {
      std::lock_guard<std::mutex> l(_fe_m);
      if (j->d.cut.lost)
        _lq->lost();
      _lq->feed(j->a.data(), j->a.size(), j->d.t_end);
      _fe->decode(j->d);
      const kp::DecoderStats st = _fe->stats();
      note_stats(st);
      if (st.acquiring) // (searching gives no fields: the other adapter is not to wait for it)
        _pic.none(_i, j->d.t_end);
      // Following a weak carrier, the decoder can hold on to noise once the signal is gone, or to a wrong start: with
      // under half of the lines locked (averaged over 0.7 s), it starts anew. A weak
      // picture has over 80 %, one barely to be made out about 60
      _locked += st.acquiring || !_follow ? 1 - _locked : (st.lock_recent - _locked) * static_cast<float>(j->a.size() / _fs / 0.7);
      if (_locked < 0.5f)
        _locked = 1, _redo = true;
    }
    std::lock_guard<std::mutex> l(_jm);
    _jspare.push_back(std::move(j));
    _jbusy = false;
    if (_jobs.empty())
      _jdone.notify_all();
  }
}

} // namespace fpv
