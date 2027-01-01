// kp_bench: what fpvDROID's analog decoder costs, stage by stage, on the machine it runs on, and what it draws.
//
//   kp_bench REC [options]     REC.cs16: int16 I Q, or REC.cs8: int8 I Q as the AIC8800D80 gives them (16 n - 120);
//                              at 20 MS/s (--rate 40e6: at 40), the carrier at --carrier Hz
//   --in float      (default) the samples as 32-bit floats, the adapter's DC line taken off by demod()
//   --in nodc       ... and not taken off
//   --in half       .cs8, arm64: as 16-bit floats (x / 4) straight from the bytes, no DC taken off
//   --in raw        .cs8, arm64: packed again as the chip sends them (a byte a sample), and from that to 16-bit floats
//                   by a table (aic8800_halves.h)
//
// Each block goes through the three stages in turn, and the CPU time of each is counted by the thread's own clock
// (CLOCK_THREAD_CPUTIME_ID): convert (int16 to the floats demod() takes), demod(), decode(). The sink's own time (the
// hash, the file) is taken off decode()'s. Printed as ms of one core per second of signal.
//   --threads 2     demod() and decode() on a thread each, as fpvNOW has them: wall time too
//   --draw-thread   decode()'s drawing on a thread of its own (DecoderOpts::draw_thread): its CPU time apart ("draw")
// (A weak signal's carrier followed on a thread of its own, --follow-thread, was tried and does not pay on a Cortex-A55:
// trials/08.)
//   --pin A,B,C     demod() and decode() on cores A and B (one thread: both on A), the drawing's thread on C
//   --hash          FNV-1a of every row drawn, in order: two builds draw the same pictures if it is the same
//   --out F.rgbx    every finished picture, 4 bytes a pixel
//   --cnr DB        noise added: its power in the stream's whole width DB under the recording's own (which is strong)
//   --prof F        where the time goes: each worker's program counter 4000 times a second, into F (tools/prof.py)
//   --events        what a flight does to a decoder, at set blocks of the recording: the comb, smooth lines, strips and the
//                   hold switched off and on again, the stream started anew, 10 ms of it lost, 40 ms of it nothing
//                   but zeros (the lock goes); for --hash with and without --draw-thread
//   --lose-lock     0.6 s of zeros in the middle and no coasting: the lock is lost and found again
//   --realtime S    S seconds in real time: the recording over and over, each block (--block 23040: the AIC8800's packet)
//                   handed to demod() when its last sample would have come; demod(), decode() and with --draw-thread the
//                   drawing on a thread each. Says how late blocks were begun, and how old a strip's newest row is
//                   when the sink has it (from the block's end to the sink: the decoder's own lag and the threads')
//   --trace         (one thread) the eight blocks that took demod() and decode() longest, and where in the recording they are
//   --seconds S     no more than this much of the recording; --loop N: N times over (the pictures tear at the seam)
// The picture switches are fpvNOW's defaults (comb, smooth lines, hold 2, noise filter, weak signal recovery, strips);
// --no-comb --no-smooth --hold N --no-noise --no-follow --no-strips --auto-levels change them, and of the decoder's own
// --float (no 16-bit floats), --no-filter (no channel filter), --no-colour, --no-filter-colour, --frames (woven).
#include <dirent.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <sys/stat.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "../../src/aic8800_halves.h"
#include "video.h"

namespace {

double now(clockid_t c) {
  timespec t;
  clock_gettime(c, &t);
  return static_cast<double>(t.tv_sec) + 1e-9 * static_cast<double>(t.tv_nsec);
}
double cpu() { return now(CLOCK_THREAD_CPUTIME_ID); }

// The sampler: a thread that wakes 4000 times a second and has each worker write down where it is.
constexpr int kMostSamples = 1 << 18;
struct Sample {
  uint64_t pc, lr;
  int stage;
};
Sample *g_samples = nullptr;
std::atomic<int> g_n_samples{0};
thread_local int t_stage = 0;  // 1 convert, 2 demod, 3 decode, 4 sink
void on_prof(int, siginfo_t *, void *ctx) {
  const int i = g_n_samples.fetch_add(1, std::memory_order_relaxed);
  if (i >= kMostSamples) return;
  const ucontext_t *u = static_cast<const ucontext_t *>(ctx);
#if defined(__aarch64__)
  g_samples[i] = {u->uc_mcontext.pc, u->uc_mcontext.regs[30], t_stage};
#else
  g_samples[i] = {static_cast<uint64_t>(u->uc_mcontext.gregs[REG_RIP]), 0, t_stage};
#endif
}

// Every thread of the program: its name, the time it ran and the time it waited for a core (/proc's schedstat), ms for
// a second of signal.
std::string threads_waited(double per_s) {
  std::string out;
  if (DIR *d = opendir("/proc/self/task")) {
    while (const dirent *e = readdir(d)) {
      if (e->d_name[0] == '.') continue;
      const std::string base = std::string("/proc/self/task/") + e->d_name;
      char name[32] = "?";
      unsigned long long ran = 0, waited = 0;
      if (FILE *f = std::fopen((base + "/comm").c_str(), "r")) {
        if (std::fscanf(f, "%31s", name) != 1) name[0] = '?';
        std::fclose(f);
      }
      if (FILE *f = std::fopen((base + "/schedstat").c_str(), "r")) {
        if (std::fscanf(f, "%llu %llu", &ran, &waited) != 2) ran = waited = 0;
        std::fclose(f);
      }
      char line[96];
      std::snprintf(line, sizeof line, " %s ran %.0f waited %.0f;", name, 1e-6 * static_cast<double>(ran) * per_s,
                    1e-6 * static_cast<double>(waited) * per_s);
      out += line;
    }
    closedir(d);
  }
  return out;
}

// The thread of that name, or 0
int thread_named(const char *name) {
  int tid = 0;
  if (DIR *d = opendir("/proc/self/task")) {
    while (const dirent *e = readdir(d)) {
      if (e->d_name[0] == '.') continue;
      char is[32] = "";
      if (FILE *f = std::fopen((std::string("/proc/self/task/") + e->d_name + "/comm").c_str(), "r")) {
        if (std::fscanf(f, "%31s", is) == 1 && !std::strcmp(is, name)) tid = std::atoi(e->d_name);
        std::fclose(f);
      }
    }
    closedir(d);
  }
  return tid;
}

void pin(int core) {
  if (core < 0) return;
  cpu_set_t s;
  CPU_ZERO(&s);
  CPU_SET(core, &s);
  if (sched_setaffinity(0, sizeof s, &s)) std::perror("pin");
}

// Noise, the same on every machine: four uniform 16-bit numbers added up (sigma 37837 before the scale).
struct Noise {
  uint64_t s = 0x9e3779b97f4a7c15ull;
  float scale = 0;
  int next() {
    s ^= s << 13, s ^= s >> 7, s ^= s << 17;
    const int v = static_cast<int>(s & 0xffff) + static_cast<int>((s >> 16) & 0xffff) +
                  static_cast<int>((s >> 32) & 0xffff) + static_cast<int>(s >> 48) - 2 * 65535;
    return static_cast<int>(std::lrintf(static_cast<float>(v) * scale));
  }
};

struct Hash {
  uint64_t h = 0xcbf29ce484222325ull;
  void add(const uint8_t *p, size_t n) {
    // (eight bytes at a time: the bytes' order is the same on the machines compared)
    size_t i = 0;
    for (; i + 8 <= n; i += 8) {
      uint64_t v;
      std::memcpy(&v, p + i, 8);
      h = (h ^ v) * 0x100000001b3ull;
    }
    for (; i < n; i++) h = (h ^ p[i]) * 0x100000001b3ull;
  }
};

}  // namespace

int main(int argc, char **argv) {
  const char *path = nullptr, *out_path = nullptr, *prof_path = nullptr;
  std::string in = "float";
  double rate = 20e6, carrier = 0, cnr = 1e9, seconds = 1e9, scale = 0;
  int threads = 1, pins[3] = {-1, -1, -1}, loops = 1, block = 8192;
  bool hash = false, events = false, lose_lock = false, trace = false;
  std::vector<std::pair<double, size_t>> block_ms;  // --trace: each block's time, and which it was
  double realtime = 0;
  kp::DecoderOpts d{};
  kp::PictureOpts p{.comb = true, .smooth_lines = true, .strips = true, .hold_frames = 2, .auto_levels = false,
                    .noise_filter = true, .follow_carrier = true};
  for (int i = 1; i < argc; i++) {
    const std::string a = argv[i];
    const auto val = [&] { return i + 1 < argc ? argv[++i] : (std::fprintf(stderr, "%s wants a value\n", a.c_str()), std::exit(2), ""); };
    if (a == "--rate") rate = std::atof(val());
    else if (a == "--in") in = val();
    else if (a == "--carrier") carrier = std::atof(val());
    else if (a == "--scale") scale = std::atof(val());
    else if (a == "--cnr") cnr = std::atof(val());
    else if (a == "--seconds") seconds = std::atof(val());
    else if (a == "--loop") loops = std::atoi(val());
    else if (a == "--block") block = std::atoi(val());
    else if (a == "--threads") threads = std::atoi(val());
    else if (a == "--pin") std::sscanf(val(), "%d,%d,%d", &pins[0], &pins[1], &pins[2]);
    else if (a == "--hash") hash = true;
    else if (a == "--draw-thread") d.draw_thread = true;
    else if (a == "--events") events = true;
    else if (a == "--trace") trace = true;
    else if (a == "--realtime") realtime = std::atof(val()), threads = 2;
    else if (a == "--lose-lock") lose_lock = true, d.coast = false;
    else if (a == "--out") out_path = val();
    else if (a == "--prof") prof_path = val();
    else if (a == "--no-comb") p.comb = false;
    else if (a == "--no-smooth") p.smooth_lines = false;
    else if (a == "--hold") p.hold_frames = static_cast<uint8_t>(std::atoi(val()) & 3);
    else if (a == "--no-noise") p.noise_filter = false;
    else if (a == "--no-follow") p.follow_carrier = false;
    else if (a == "--no-strips") p.strips = false;
    else if (a == "--auto-levels") p.auto_levels = true;
    else if (a == "--float") d.half_floats = false;
    else if (a == "--no-filter") d.channel_filter = false;
    else if (a == "--filter-in") d.channel_filter_in = true;
    else if (a == "--no-colour") d.colour = false;
    else if (a == "--no-filter-colour") d.filter_colour = false;
    else if (a == "--frames") d.fields = false;
    else if (a == "--ntsc") d.std_force = 1;
    else if (a == "--pal") d.std_force = 2;
    else if (a[0] == '-') return std::fprintf(stderr, "what is %s?\n", a.c_str()), 2;
    else path = argv[i];
  }
  if (!path) return std::fprintf(stderr, "kp_bench REC.cs16 [options]: see bench.cpp\n"), 2;
  const bool bytes = std::string(path).ends_with(".cs8");
#if !defined(__aarch64__)
  if (in == "half" || in == "raw") in = "nodc";  // (no 16-bit floats here: the same samples as 32-bit ones)
#endif
  if (!bytes && in != "float" && in != "nodc") return std::fprintf(stderr, "--in %s wants a .cs8\n", in.c_str()), 2;
  const bool halves = in == "half" || in == "raw";
  if (scale == 0) scale = bytes ? 128 : 32768;
  d.full_scale = static_cast<float>(halves ? scale / 4 : scale);

  const int fd = open(path, O_RDONLY);
  struct stat st;
  if (fd < 0 || fstat(fd, &st)) return std::perror(path), 1;
  const size_t each = bytes ? 2 : 4;
  size_t total = static_cast<size_t>(st.st_size) / each;
  const void *map = mmap(nullptr, static_cast<size_t>(st.st_size), PROT_READ, MAP_PRIVATE, fd, 0);
  if (map == MAP_FAILED) return std::perror("mmap"), 1;
  const int16_t *rec = static_cast<const int16_t *>(map);
  const int8_t *rec8 = static_cast<const int8_t *>(map);
  total = std::min(total, static_cast<size_t>(seconds * rate)) & ~size_t{15};
  { // (read once, so that no stage waits for the file)
    volatile int sum = 0;
    for (size_t i = 0; i < each * total; i += 1024) sum = sum + rec8[i];
  }

  Noise noise;
  std::vector<int8_t> noisy;
  if (cnr < 1e8) {
    double pw = 0;
    const size_t n = std::min<size_t>(total, 4000000);
    for (size_t i = 0; i < 2 * n; i++) pw += bytes ? static_cast<double>(rec8[i]) * rec8[i] : static_cast<double>(rec[i]) * rec[i];
    pw /= static_cast<double>(n);  // I^2 + Q^2
    const double sigma = std::sqrt(pw / 2 / std::pow(10, cnr / 10));  // of I and of Q
    noise.scale = static_cast<float>(sigma / 37837.2);
    std::fprintf(stderr, "noise: sigma %.0f on I and on Q, the recording's rms %.0f\n", sigma, std::sqrt(pw / 2));
    if (bytes) {  // (ahead of time, and in the chip's 16 steps again)
      noisy.resize(2 * total);
      for (size_t i = 0; i < 2 * total; i++)
        noisy[i] = static_cast<int8_t>(16 * std::clamp((rec8[i] + noise.next() + 128) >> 4, 0, 15) - 120);
      rec8 = noisy.data();
      noise.scale = 0;
    }
  }
  std::vector<uint8_t> raw;  // --in raw: a byte a sample, as aic8800_unpack.h reads them
  if (in == "raw") {
    raw.resize(total);
    const auto nib = [&](size_t i) { return static_cast<unsigned>((rec8[i] + 120) >> 4) & 15; };
    for (size_t w = 0; w < total; w += 4) {
      raw[w + 3] = static_cast<uint8_t>(nib(2 * w) << 4 | nib(2 * w + 4));      // I0 I2
      raw[w + 2] = static_cast<uint8_t>(nib(2 * w + 2) << 4 | nib(2 * w + 6));  // I1 I3
      raw[w + 1] = static_cast<uint8_t>(nib(2 * w + 1) << 4 | nib(2 * w + 5));  // Q0 Q2
      raw[w + 0] = static_cast<uint8_t>(nib(2 * w + 3) << 4 | nib(2 * w + 7));  // Q1 Q3
    }
  }

  FILE *out = out_path ? std::fopen(out_path, "wb") : nullptr;
  Hash h;
  uint64_t frames = 0, pictures = 0, rows = 0;
  double t_sink = 0;
  std::vector<uint8_t> whole;
  std::unique_ptr<kp::FrontEnd> fe;
  // The workers' threads, for the sampler
  std::mutex prof_m;
  std::vector<pthread_t> workers;
  const auto sampled = [&] {
    if (!prof_path) return;
    std::lock_guard<std::mutex> l(prof_m);
    workers.push_back(pthread_self());
  };
  std::vector<float> ages;  // --realtime: every strip's age at the sink, ms
  bool draw_seen = false;  // the drawing has a thread of its own, and that has called the sink ...
  double t_draw_now = 0;   // ... and its CPU time as the sink last ended (all but the last lines' few)
  const auto sink = [&](const kp::Frame &f) {
    if (d.draw_thread && !draw_seen) {
      draw_seen = true;
      pin(pins[2]);
      prctl(PR_SET_NAME, "draw");
      t_stage = 5;
      sampled();
    }
    const double t0 = cpu();
    const int stage = std::exchange(t_stage, 4);
    if (realtime > 0 && f.times.t_last > 0) ages.push_back(static_cast<float>(1e3 * (now(CLOCK_MONOTONIC) - f.times.t_last)));
    frames++, rows += static_cast<uint64_t>(f.y1 - f.y0);
    if (f.finished()) pictures++;
    const size_t stride = static_cast<size_t>(f.width) * 4;
    if (hash) h.add(f.data + static_cast<size_t>(f.y0) * stride, static_cast<size_t>(f.y1 - f.y0) * stride);
    if (out && f.finished()) {
      whole.resize(stride * static_cast<size_t>(f.height));
      f.copy_rows(whole.data(), 0, f.height);
      std::fwrite(whole.data(), 1, whole.size(), out);
    }
    t_stage = stage;
    const double t1 = cpu();
    t_sink += t1 - t0;
    t_draw_now = t1;
  };
  // (a thread has its maker's name: the decoder's own are made now, and the drawing's names itself in the sink)
  prctl(PR_SET_NAME, "follower");
  fe = std::make_unique<kp::FrontEnd>(rate, carrier, sink, d, p);
  prctl(PR_SET_NAME, "demod");

  std::atomic<bool> prof_stop{false};
  std::thread sampler;
  if (prof_path) {
    g_samples = new Sample[kMostSamples];
    struct sigaction sa {};
    sa.sa_sigaction = on_prof, sa.sa_flags = SA_SIGINFO | SA_RESTART;
    sigaction(SIGUSR1, &sa, nullptr);
    sampler = std::thread([&] {
      int wakes = 0, follower = 0;
      timespec t;
      clock_gettime(CLOCK_MONOTONIC, &t);
      while (!prof_stop.load()) {
        t.tv_nsec += 250000;
        if (t.tv_nsec >= 1000000000) t.tv_nsec -= 1000000000, t.tv_sec++;
        clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &t, nullptr);
        std::lock_guard<std::mutex> l(prof_m);
        for (pthread_t w : workers) pthread_kill(w, SIGUSR1);
        // (the follower's thread is the decoder's own: found by its name, now and then; its samples are of stage 0)
        if (++wakes % 2000 == 1000) follower = thread_named("follower");
        if (follower > 0) syscall(SYS_tgkill, getpid(), follower, SIGUSR1);
      }
    });
  }

  double t_convert = 0, t_demod = 0, t_decode = 0;
  std::string waited;  // every thread's time, and its time waiting for a core
  double late_most = 0, late_sum = 0;  // --realtime: blocks begun after their time, by how much
  size_t late_n = 0, turns_done = 0;
  std::vector<double> late_at, late_by;  // ... and where in the signal each of them was, s, and by how much
  const size_t blocks = (total + static_cast<size_t>(block) - 1) / static_cast<size_t>(block);
  const auto convert = [&](size_t b, kp::IqBlock &blk) {
    const size_t from = b * static_cast<size_t>(block), n = std::min<size_t>(static_cast<size_t>(block), total - from);
#if defined(__aarch64__)
    if (halves) {
      blk.as_halves(n);
      if (in == "raw") kp::aic8800_halves(raw.data() + from, n, blk.r.data(), blk.i.data());
      else kp::cs8_halves(rec8 + 2 * from, n, blk.r.data(), blk.i.data());
      return;
    }
#endif
    std::vector<kp::cf> &x = blk.as_floats(n);
    blk.adapter_lines = in == "float";
    if (bytes) {
      const int8_t *s = rec8 + 2 * from;
      for (size_t i = 0; i < n; i++) x[i] = kp::cf(s[2 * i], s[2 * i + 1]);
      return;
    }
    const int16_t *s = rec + 2 * from;
    if (noise.scale > 0) {
      for (size_t i = 0; i < n; i++)
        x[i] = kp::cf(static_cast<float>(std::clamp(s[2 * i] + noise.next(), -32767, 32767)),
                      static_cast<float>(std::clamp(s[2 * i + 1] + noise.next(), -32767, 32767)));
    } else {
      for (size_t i = 0; i < n; i++) x[i] = kp::cf(s[2 * i], s[2 * i + 1]);
    }
  };

  // --events: what happens at block b (of 3900 in 1.6 s), to the samples, to how the block follows on, to the switches
  const auto happen = [&](size_t b, kp::IqBlock &x) {
    kp::StreamCut cut;
    const auto zeros = [&] {
      std::fill(x.iq.begin(), x.iq.end(), kp::cf{});
      std::fill(x.r.begin(), x.r.end(), uint16_t{0});
      std::fill(x.i.begin(), x.i.end(), uint16_t{0});
    };
    if (lose_lock && b >= 1000 && b < 2500) zeros();
    if (!events) return cut;
    kp::PictureOpts now = p;
    if (b >= 400 && b < 500) now.comb = false;
    if (b >= 700 && b < 800) now.smooth_lines = false;
    if (b >= 2100 && b < 2300) now.strips = !p.strips;
    if (b >= 2700 && b < 2800) now.hold_frames = 0;
    if (b >= 3000 && b < 3003) now.comb = false;  // (a few lines only)
    fe->set_picture(now);
    if (b == 1000) cut.gap = true;
    if (b == 1300) cut.lost = 200000;
    if (b >= 1600 && b < 1700) zeros();
    return cut;
  };

  const double wall0 = now(CLOCK_MONOTONIC), all0 = now(CLOCK_PROCESS_CPUTIME_ID);
  if (threads < 2) {
    pin(pins[0]);
    sampled();
    kp::IqBlock x;
    kp::Demodulated dm;
    for (int l = 0; l < loops; l++)
      for (size_t b = 0; b < blocks; b++) {
        const double t0 = cpu();
        t_stage = 1;
        convert(b, x);
        const double t1 = cpu();
        t_stage = 2;
        const kp::StreamCut cut = happen(b, x);
        fe->demod(x, dm, cut);
        const double t2 = cpu();
        t_stage = 3;
        fe->decode(dm);
        const double t3 = cpu();
        t_convert += t1 - t0, t_demod += t2 - t1, t_decode += t3 - t2;
        if (trace) block_ms.push_back({1e3 * (t3 - t1), static_cast<size_t>(l) * blocks + b});
      }
    if (noise.scale > 0) t_convert = 0;  // (the noise's own time is in it)
  } else {
    // demod() ahead of decode() by a queue of a few blocks, which go round
    constexpr int kQueue = 8;
    kp::Demodulated q[kQueue];
    std::mutex m;
    std::condition_variable cv;
    size_t made = 0, taken = 0;
    bool done = false;
    const size_t whole = total / static_cast<size_t>(block);  // (--realtime: whole blocks only, round and round)
    const size_t turns = realtime > 0 ? static_cast<size_t>(realtime * rate / block) : blocks * static_cast<size_t>(loops);
    const double run_s = realtime > 0 ? static_cast<double>(turns) * block / rate : static_cast<double>(total) * loops / rate;
    std::thread decoder([&] {
      pin(pins[1]);
      prctl(PR_SET_NAME, "decode");
      sampled();
      t_stage = 3;
      const double t0 = cpu();
      for (;;) {
        {
          std::unique_lock<std::mutex> l(m);
          cv.wait(l, [&] { return taken < made || done; });
          if (taken == made) break;
        }
        fe->decode(q[taken % kQueue]);
        {
          std::lock_guard<std::mutex> l(m);
          taken++;
        }
        cv.notify_all();
      }
      t_decode = cpu() - t0;
      waited = threads_waited(1 / run_s);  // (while all of them are there)
    });
    pin(pins[0]);
    sampled();
    kp::IqBlock x;
    const double t0 = cpu();
    for (size_t it = 0; it < turns; it++) {
        const size_t b = realtime > 0 ? it % whole : it % blocks;
        double due = 0;
        if (realtime > 0) {  // the block is there when its last sample is
          due = wall0 + static_cast<double>(it + 1) * block / rate;
          const double late = now(CLOCK_MONOTONIC) - due;
          if (late < 0) {
            timespec t{static_cast<time_t>(due), static_cast<long>((due - std::floor(due)) * 1e9)};
            clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &t, nullptr);
          } else {
            late_most = std::max(late_most, late), late_sum += late, late_n += late > 1e-3;
            if (late > 1e-3) late_at.push_back(static_cast<double>(it) * block / rate), late_by.push_back(late);
          }
        }
        t_stage = 1;
        const double c0 = cpu();
        convert(b, x);
        t_convert += cpu() - c0;
        {
          std::unique_lock<std::mutex> lk(m);
          cv.wait(lk, [&] { return made - taken < kQueue; });
        }
        t_stage = 2;
        const kp::StreamCut cut = happen(b, x);
        fe->demod(x, q[made % kQueue], cut);
        q[made % kQueue].t_end = due;
        {
          std::lock_guard<std::mutex> lk(m);
          made++;
        }
        cv.notify_all();
      }
    turns_done = turns;
    t_demod = cpu() - t0 - t_convert;
    if (noise.scale > 0) t_convert = 0;
    {
      std::lock_guard<std::mutex> lk(m);
      done = true;
    }
    cv.notify_all();
    decoder.join();
  }
  if (prof_path) {
    prof_stop = true;
    sampler.join();
  }
  const kp::DecoderStats s = fe->stats();
  const bool halves_in = fe->takes_halves();
  if (waited.empty()) waited = threads_waited(rate / (static_cast<double>(total) * loops));
  fe.reset();  // (the drawing's thread draws what it still has, and ends)
  const double wall = now(CLOCK_MONOTONIC) - wall0, all = now(CLOCK_PROCESS_CPUTIME_ID) - all0;
  double t_draw = 0;
  if (draw_seen) t_draw = t_draw_now - t_sink;
  else t_decode -= t_sink;

  if (prof_path) {
    FILE *f = std::fopen(prof_path, "w");
    const int n = std::min(g_n_samples.load(), kMostSamples);
    for (int i = 0; i < n; i++)
      std::fprintf(f, "%llx %llx %d\n", static_cast<unsigned long long>(g_samples[i].pc),
                   static_cast<unsigned long long>(g_samples[i].lr), g_samples[i].stage);
    std::fclose(f);
  }
  if (out) std::fclose(out);

  const double sig = realtime > 0 ? static_cast<double>(turns_done) * block / rate : static_cast<double>(total) * loops / rate;
  const double k = 1000 / sig;
  char draw[32] = "";
  if (draw_seen) std::snprintf(draw, sizeof draw, " draw %.0f", t_draw * k);
  std::printf("%s %.2f s of signal: convert %.0f demod %.0f decode %.0f%s ms/s (sink %.0f); all %.0f, wall %.0f ms/s; %s, %llu pictures, "
              "%llu frames, %llu rows, lock %.0f %%, sync snr %.0f, filter %.1f MHz, %s floats",
              threads < 2 ? "1 thread" : "2 threads", sig, t_convert * k, t_demod * k, t_decode * k, draw, t_sink * k, all * k, wall * k,
              s.std_name, static_cast<unsigned long long>(pictures), static_cast<unsigned long long>(frames),
              static_cast<unsigned long long>(rows), 100 * s.lock_recent, s.sync_snr, s.filter_mhz,
              halves_in ? "16-bit" : "32-bit");
  if (hash) std::printf(", hash %016llx", static_cast<unsigned long long>(h.h));
  std::printf("\nthreads, ms for a second of signal (demod: and what it did before the run; waited: for a core):%s", waited.c_str());
  if (trace && !block_ms.empty()) {
    std::vector<std::pair<double, size_t>> by = block_ms;
    std::sort(by.begin(), by.end());
    std::printf("\nblocks of %.2f ms of signal: half took under %.2f ms, the longest:", 1e3 * block / rate, by[by.size() / 2].first);
    for (size_t i = 0; i < 8 && i < by.size(); i++) {
      const auto &[ms, at] = by[by.size() - 1 - i];
      std::printf(" %.1f ms (turn %zu, %.3f s in)", ms, at / blocks + 1, static_cast<double>(at % blocks) * block / rate);
    }
  }
  if (realtime > 0 && !late_at.empty()) {
    // Where in the recording the late blocks were (its seam is at 0), and their runs: a run is of blocks no further
    // apart than 20 ms.
    const double turn = static_cast<double>(total / static_cast<size_t>(block)) * block / rate;
    int tenths[32] = {};
    for (double t : late_at) tenths[std::min(static_cast<int>(std::fmod(t, turn) * 10), 31)]++;
    std::printf("\nthe blocks begun late, by tenths of a second after the recording's seam (a turn is %.2f s):", turn);
    for (int i = 0; i <= static_cast<int>(turn * 10) && i < 32; i++) std::printf(" %d", tenths[i]);
    struct Run { double from, to, most; int blocks; };
    std::vector<Run> runs;
    for (size_t i = 0; i < late_at.size(); i++) {
      if (runs.empty() || late_at[i] - runs.back().to > 0.02) runs.push_back({late_at[i], late_at[i], 0, 0});
      runs.back().to = late_at[i], runs.back().most = std::max(runs.back().most, late_by[i]), runs.back().blocks++;
    }
    size_t at_seam = 0;
    for (const Run &r : runs) at_seam += std::fmod(r.from, turn) < 0.1;
    std::printf("\n%zu runs of late blocks, %zu of them begun within 0.1 s after a seam; the first, as s in (after the seam) blocks, ms at worst:",
                runs.size(), at_seam);
    for (size_t i = 0; i < 16 && i < runs.size(); i++)
      std::printf(" %.2f (%.2f) %d, %.1f;", runs[i].from, std::fmod(runs[i].from, turn), runs[i].blocks, 1e3 * runs[i].most);
  }
  if (realtime > 0 && !ages.empty()) {
    std::sort(ages.begin(), ages.end());
    double sum = 0;
    for (float a : ages) sum += a;
    std::printf("\nreal time: %zu of %zu blocks begun over 1 ms late, the latest %.1f ms; a strip's newest row at the sink: "
                "%.1f ms old in the mean, half under %.1f, 99 %% under %.1f, the oldest %.1f (%zu strips)",
                late_n, turns_done, late_most * 1e3, sum / static_cast<double>(ages.size()), ages[ages.size() / 2],
                ages[ages.size() * 99 / 100], ages.back(), ages.size());
  }
  std::printf("\n");
  return 0;
}
