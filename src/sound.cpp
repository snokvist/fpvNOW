// SPDX-License-Identifier: GPL-2.0-only
#include "sound.h"

#include <gst/app/gstappsrc.h>
#include <gst/gst.h>

#include <chrono>
#include <cstdio>
#include <string>

namespace fpv {
namespace {

// One packet waits (20 ms), so that the next may come late or be missing: then Opus makes one up (plc). The rest of the
// delay is the output's buffer. The camera's clock is not this one's: the output corrects that in steps of 20 ms (its own
// 40 ms is all of the delay). Packets numbered half a second on or back are a camera that started again
constexpr const char *kPipeline = "appsrc name=src is-live=true format=time do-timestamp=true block=false max-bytes=0 max-buffers=16 leaky-type=downstream "
                                  "caps=application/x-rtp,media=audio,clock-rate=48000,encoding-name=OPUS,payload=98 ! "
                                  "rtpjitterbuffer name=wait latency=20 do-lost=true max-dropout-time=500 max-misorder-time=500 ! rtpopusdepay ! opusdec plc=true ! "
                                  "pulsesink client-name=fpvNOW buffer-time=20000 latency-time=5000 alignment-threshold=20000000 discont-wait=200000000";

} // namespace

Sound::Sound(bool on) : _on(on) { _thread = std::thread(&Sound::run, this); }

Sound::~Sound() {
  _stop = true;
  _thread.join();
}

void Sound::packet(const uint8_t *opus, size_t n, uint16_t seq, uint32_t time) {
  _heard = true;
  std::unique_lock l(_m, std::try_to_lock);
  if (!l || !_pipe)
    return;
  const uint8_t rtp[12] = {0x80, 98, uint8_t(seq >> 8), uint8_t(seq), uint8_t(time >> 24), uint8_t(time >> 16), uint8_t(time >> 8), uint8_t(time)};
  GstBuffer *b = gst_buffer_new_allocate(nullptr, sizeof rtp + n, nullptr);
  gst_buffer_fill(b, 0, rtp, sizeof rtp);
  gst_buffer_fill(b, sizeof rtp, opus, n);
  gst_app_src_push_buffer(GST_APP_SRC(_src), b);
}

uint64_t Sound::made_up() const {
  std::lock_guard l(_m);
  guint64 lost = 0;
  if (GstElement *wait = _pipe ? gst_bin_get_by_name(GST_BIN(_pipe), "wait") : nullptr) {
    GstStructure *s = nullptr;
    g_object_get(wait, "stats", &s, nullptr);
    gst_structure_get_uint64(s, "num-lost", &lost);
    gst_structure_free(s);
    gst_object_unref(wait);
  }
  return lost;
}

bool Sound::open() {
  GError *e = nullptr;
  GstElement *pipe = gst_parse_launch(kPipeline, &e);
  std::string why = e ? e->message : "";
  g_clear_error(&e);
  if (pipe && why.empty() && gst_element_set_state(pipe, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE)
    why = "no sound output";
  if (!pipe || !why.empty()) {
    if (pipe)
      gst_element_set_state(pipe, GST_STATE_NULL), gst_object_unref(pipe);
    std::fprintf(stderr, "sound: %s\n", why.c_str());
    return false;
  }
  std::lock_guard l(_m);
  _pipe = pipe, _src = gst_bin_get_by_name(GST_BIN(pipe), "src");
  return true;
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
  Clock::time_point next; // (after a failure: again in 5 s)
  while (!_stop) {
    if (!_pipe) {
      if (!_on || !_heard || Clock::now() < next)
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
    } else if (m) {
      GError *e = nullptr;
      gst_message_parse_error(m, &e, nullptr);
      std::fprintf(stderr, "sound: %s\n", e ? e->message : "error");
      g_clear_error(&e);
      failed = true, next = Clock::now() + std::chrono::seconds(5);
    }
    if (m)
      gst_message_unref(m);
    if (failed || !_on)
      close();
  }
  if (_pipe)
    close();
}

} // namespace fpv
