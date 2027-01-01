// SPDX-License-Identifier: GPL-2.0-only
// The sound: a digital camera's (venc's Opus, 48 kHz mono, 20 ms a packet), which comes with the video, or an analog video
// transmitter's (fm_sound.h: samples). Played through GStreamer, about 40 ms after it came. Not tied to the picture: each
// is out as soon as it can be. Opened and closed on a thread of its own, so that a sound server that hangs or goes away
// holds up neither the video nor the screen (only fpvNOW's end).
#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>

typedef struct _GstElement GstElement;

namespace fpv {

class Sound {
public:
  Sound();
  ~Sound();
  enum class Of { Off, Digital, Analog };
  void set(Of what) { _want = what; } // (off at first)
  // A packet as it comes, with its RTP number and time: never waits. The output opens at the first one
  void packet(const uint8_t *opus, size_t n, uint16_t seq, uint32_t time);
  void samples(const int16_t *s, size_t n, bool silent); // ... or a block of samples (FmSound's), likewise; the output
                                                         // opens at the first that is not silent

private:
  void run();
  bool open();
  void close();
  void say(const std::string &why);

  void push(Of what, const void *head, size_t h, const void *data, size_t n);

  std::atomic<Of> _want{Of::Off};
  std::atomic<bool> _heard{false}, _stop{false};
  Of _open = Of::Off; // what the pipeline is for, or is to be
  std::string _said; // the last failure
  bool _alsa = false; // the sound card itself
  std::atomic<double> _fed{0}; // (steady_s) the last samples went in
  std::mutex _m; // the pipeline, made and ended by _thread
  GstElement *_pipe = nullptr, *_src = nullptr;
  std::thread _thread;
};

} // namespace fpv
