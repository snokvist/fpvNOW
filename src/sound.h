// SPDX-License-Identifier: GPL-2.0-only
// The camera's sound: venc's Opus (48 kHz mono, 20 ms a packet), which comes with the video, played through GStreamer
// about 40 ms after it came. Not tied to the picture: each is out as soon as it can be. Opened and closed on a thread of
// its own, so that a sound server that hangs or goes away holds up neither the video nor the screen.
#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <thread>

typedef struct _GstElement GstElement;

namespace fpv {

class Sound {
public:
  explicit Sound(bool on);
  ~Sound();
  void set(bool on) { _on = on; }
  // A packet as it comes, with its RTP number and time: never waits. The output opens at the first one
  void packet(const uint8_t *opus, size_t n, uint16_t seq, uint32_t time);
  // Those the decoder had to make up for, lost or too late, since the output was opened
  uint64_t made_up() const;

private:
  void run();
  bool open();
  void close();

  std::atomic<bool> _on, _heard{false}, _stop{false};
  mutable std::mutex _m; // the pipeline, made and ended by _thread
  GstElement *_pipe = nullptr, *_src = nullptr;
  std::thread _thread;
};

} // namespace fpv
