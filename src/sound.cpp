// SPDX-License-Identifier: GPL-2.0-only
#include "sound.h"

#include "decode.h"
#include "fm_sound.h"
#include "h265.h"
#include "sound_pace.h"

#include <gst/app/gstappsrc.h>
#include <gst/gst.h>

#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

namespace fpv {
namespace {

// Digital: one packet waits (20 ms), so that the next may come late or be missing: then Opus makes one up (plc). Packets
// numbered half a second on or back are a camera that started again
constexpr const char *kDigital = "caps=application/x-rtp,media=audio,clock-rate=48000,encoding-name=OPUS,payload=98 ! "
                                 "rtpjitterbuffer latency=20 do-lost=true max-dropout-time=500 max-misorder-time=500 ! rtpopusdepay ! opusdec name=decoder plc=true ! audio/x-raw,format=S16LE,channels=1,rate=48000";
// Analog: its blocks come evenly; one more of them (10 ms) is what the Steam Deck's output needs to have no gaps
constexpr const char *kAnalog = "min-latency=10000000 caps=audio/x-raw,format=S16LE,layout=interleaved,channels=1,rate=";
// The rest of the delay is the output's reserve. Neither the sender's clock nor the sound card's is this PC's: a camera's is followed
// (sound_pace.h); the output corrects analog's in steps of 20 ms, the sound card's of 10 (its own 40 ms are all of the reserve)
constexpr const char *kIn = "appsrc name=src is-live=true format=time do-timestamp=true block=false max-bytes=0 max-buffers=16 leaky-type=downstream ";
constexpr const char *kPulse = " ! pulsesink name=out client-name=fpvNOW"; // (PulseAudio, or PipeWire as it)
constexpr const char *kAlsa = " ! audioconvert ! audioresample ! alsasink name=out"; // where there is neither (a small board): the first sound card itself
constexpr const char *kReserve = " alignment-threshold=20000000 discont-wait=200000000 drift-tolerance=10000";
constexpr const char *kQuick = " buffer-time=20000 latency-time=5000";
// (a small board: with 20 ms the sound card ran dry all the time beside the decoder, and began again each time: half a core. MEASURED on a Radxa Zero 3W)
constexpr const char *kAmple = " buffer-time=60000 latency-time=15000";

// Around the decoder: a packet's time is taken before it, as the decoder's own go on by its samples, and then jump by 20 ms
struct Follow {
  SoundPace pace;
  double at = 0; // the next block's
};
GstPadProbeReturn packet_in(GstPad *, GstPadProbeInfo *info, gpointer f) {
  if (const GstBuffer *b = GST_PAD_PROBE_INFO_BUFFER(info); GST_BUFFER_PTS_IS_VALID(b))
    static_cast<Follow *>(f)->at = static_cast<double>(GST_BUFFER_PTS(b)) / GST_SECOND;
  return GST_PAD_PROBE_OK;
}
GstPadProbeReturn block_out(GstPad *, GstPadProbeInfo *info, gpointer p) {
  Follow &f = *static_cast<Follow *>(p);
  GstBuffer *b = GST_PAD_PROBE_INFO_BUFFER(info);
  GstMapInfo m;
  if (gst_buffer_get_size(b) < 2 || !gst_buffer_map(b, &m, GST_MAP_READ))
    return GST_PAD_PROBE_OK;
  const size_t n = m.size / 2;
  double at = f.at;
  auto *v = new std::vector<int16_t>(f.pace.run(reinterpret_cast<const int16_t *>(m.data), n, at));
  f.at += static_cast<double>(n) / 48000; // (one that Opus makes up for a lost packet comes without a time)
  gst_buffer_unmap(b, &m);
  gst_buffer_unref(b);
  b = gst_buffer_new_wrapped_full(GST_MEMORY_FLAG_READONLY, v->data(), 2 * v->size(), 0, 2 * v->size(), v, [](gpointer o) { delete static_cast<std::vector<int16_t> *>(o); });
  GST_BUFFER_PTS(b) = static_cast<GstClockTime>(std::max(0., at) * GST_SECOND), GST_BUFFER_DURATION(b) = v->size() * GST_SECOND / 48000;
  if (f.pace.anew()) // (as the decoder had it; PulseAudio comes back as soon without it, MEASURED)
    GST_BUFFER_FLAG_SET(b, GST_BUFFER_FLAG_DISCONT);
  info->data = b;
  return GST_PAD_PROBE_OK;
}

} // namespace

Sound::Sound() { _thread = std::thread(&Sound::run, this); }

Sound::~Sound() {
  _stop = true;
  _thread.join();
}

void Sound::packet(const uint8_t *opus, size_t n, uint16_t seq, uint32_t time) {
  _heard = true;
  const uint8_t rtp[12] = {0x80, 98, uint8_t(seq >> 8), uint8_t(seq), uint8_t(time >> 24), uint8_t(time >> 16), uint8_t(time >> 8), uint8_t(time)};
  push(Of::Digital, rtp, sizeof rtp, opus, n);
}

void Sound::samples(const int16_t *s, size_t n, bool silent) {
  if (!silent)
    _heard = true;
  push(Of::Analog, nullptr, 0, s, 2 * n);
}

void Sound::push(Of what, const void *head, size_t h, const void *data, size_t n) {
  std::unique_lock l(_m, std::try_to_lock);
  if (!l || !_pipe || _open != what)
    return;
  GstBuffer *b = gst_buffer_new_allocate(nullptr, h + n, nullptr);
  gst_buffer_fill(b, 0, head, h);
  gst_buffer_fill(b, h, data, n);
  gst_app_src_push_buffer(GST_APP_SRC(_src), b);
}

bool Sound::open() {
  const char *out = kPulse;
  try {
    if (!find_element("pulsesink") && find_element("alsasink")) // (GStreamer started)
      out = kAlsa;
    _alsa = out == kAlsa;
  } catch (const std::exception &e) {
    return say(e.what()), false;
  }
  GError *e = nullptr;
  GstElement *pipe = gst_parse_launch((kIn + (_open == Of::Digital ? std::string(kDigital) : kAnalog + std::to_string(FmSound::kRate)) + out + kReserve + (_alsa ? kAmple : kQuick)).c_str(), &e);
  std::string why = e ? e->message : "";
  g_clear_error(&e);
  if (GstElement *decoder = pipe ? gst_bin_get_by_name(GST_BIN(pipe), "decoder") : nullptr) {
    auto *f = new Follow;
    GstPad *in = gst_element_get_static_pad(decoder, "sink"), *outward = gst_element_get_static_pad(decoder, "src");
    gst_pad_add_probe(in, GST_PAD_PROBE_TYPE_BUFFER, packet_in, f, nullptr);
    gst_pad_add_probe(outward, GST_PAD_PROBE_TYPE_BUFFER, block_out, f, [](gpointer p) { delete static_cast<Follow *>(p); });
    gst_object_unref(in), gst_object_unref(outward), gst_object_unref(decoder);
  }
  const bool failed = !pipe || !why.empty() || gst_element_set_state(pipe, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE;
  if (failed && pipe && why.empty())
    why = bus_error(pipe);
  if (failed || !why.empty()) {
    if (pipe)
      gst_element_set_state(pipe, GST_STATE_NULL), gst_object_unref(pipe);
    say(why.empty() ? "no output" : why);
    return false;
  }
  std::lock_guard l(_m);
  _pipe = pipe, _src = gst_bin_get_by_name(GST_BIN(pipe), "src");
  return true;
}

void Sound::say(const std::string &why) { // (once, not at every try)
  if (why != _said)
    std::fprintf(stderr, "sound: %s\n", why.c_str());
  _said = why;
}

void Sound::close() {
  GstElement *pipe, *src;
  {
    std::lock_guard l(_m);
    pipe = _pipe, src = _src, _pipe = _src = nullptr;
  }
  gst_element_set_state(pipe, GST_STATE_NULL);
  gst_object_unref(src);
  gst_object_unref(pipe);
}

void Sound::run() {
  using Clock = std::chrono::steady_clock;
  // A screen's sound goes with its picture: the kernel stops the stream whenever a screen is plugged in or its mode is set, "to notify user to
  // re-open" (hdmi-codec.c), and alsasink goes on asking it without a pause (MEASURED on a Radxa Zero 3W: a whole core). It is opened again then
  double looked = 0, reopened = 0;
  int stood = 0;
  const auto stands = [&] {
    const double now = steady_s();
    if (!_alsa || now < looked + 0.1)
      return false;
    looked = now;
    bool stopped = false;
    for (int card = 0; card < 4; card++)
      for (int pcm = 0; pcm < 4; pcm++) {
        std::ifstream in("/proc/asound/card" + std::to_string(card) + "/pcm" + std::to_string(pcm) + "p/sub0/status");
        std::string state, owner, colon, id;
        if (std::getline(in, state) && state == "state: SETUP" && in >> owner >> colon >> id) // (ours: one of our threads opened it)
          stopped |= access(("/proc/self/task/" + id).c_str(), F_OK) == 0;
      }
    stood = stopped ? stood + 1 : 0;
    return stood >= 2;
  };
  Clock::time_point next; // (after a failure: again in 5 s)
  while (!_stop) {
    if (_want != _open) { // (then opened at the first that comes)
      if (_pipe)
        close();
      std::lock_guard l(_m);
      _open = _want, _heard = false;
    }
    if (!_pipe) {
      if (_open == Of::Off || !_heard || Clock::now() < next)
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
      else if (!open())
        next = Clock::now() + std::chrono::seconds(5);
      continue;
    }
    GstBus *bus = gst_element_get_bus(_pipe);
    GstMessage *m = gst_bus_timed_pop_filtered(bus, 50 * GST_MSECOND, static_cast<GstMessageType>(GST_MESSAGE_ERROR | GST_MESSAGE_LATENCY));
    gst_object_unref(bus);
    bool failed = false;
    if (m && GST_MESSAGE_TYPE(m) == GST_MESSAGE_LATENCY) {
      gst_bin_recalculate_latency(GST_BIN(_pipe)); // (the output's is known once it is open)
      _said.clear();
    } else if (m) {
      GError *e = nullptr;
      gst_message_parse_error(m, &e, nullptr);
      say(e ? e->message : "error");
      g_clear_error(&e);
      failed = true, next = Clock::now() + std::chrono::seconds(5);
    }
    if (m)
      gst_message_unref(m);
    if (!failed && stands()) {
      failed = true, stood = 0;
      if (const double now = steady_s(); now > reopened + 5)
        reopened = now, std::fprintf(stderr, "sound: the sound card has stopped: opened again\n");
      else // (that did not help)
        next = Clock::now() + std::chrono::seconds(5);
    }
    if (failed)
      close();
  }
  if (_pipe)
    close();
}

} // namespace fpv
