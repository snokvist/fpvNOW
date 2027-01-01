// SPDX-License-Identifier: GPL-2.0-only
// Digital video: H.265 over RTP, as waybeam-now's now_link hands it out (--video-out), decoded on the graphics chip
// (GStreamer's VA-API plugin), or by a Rockchip board's video decoder (mpp.h), into buffers that the window or the display
// takes as they are, without a copy. waybeam-now's own H265Depay puts the frames together. The camera sends no keyframes:
// the picture builds up over the first frames, and one with a loss in it is shown all the same (it heals within the refresh):
// the slices it lacks are written anew first, as "the same as in the picture before" (slice_repair.h), so that the decoder gets a valid one.
#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include "../external/waybeam-now/include/now/h265_depay.h"
#include "gpu_frame.h"
#include "slice_repair.h"

typedef struct _GstElement GstElement;
typedef struct _GstAppSink GstAppSink;

namespace fpv {

struct Field;
class MppDecoder;

// A socket for datagrams from this PC: "@name" (an abstract Unix one). Throws when taken
int bind_datagrams(const std::string &name);

// GStreamer, started at the first call, has this element: in the system or, for those of its VA-API plugin where that has
// none (SteamOS), in gst/ beside the program. Throws when it does not start
bool find_element(const char *name);
std::string bus_error(GstElement *pipe, double wait_s = 0); // the first error since the last look, or until all is through; "" none

class H265Video {
public:
  // in: where the packets come (bind_datagrams); sound: gets those of the camera's sound, on the thread that receives.
  // frame: gets each frame there, and when it was in. Throws when `in` is taken, or without a decoder
  using FrameSink = std::function<void(const now::AccessUnit &au, double t)>;
  H265Video(const std::string &in, now::H265Depay::AudioSink sound, FrameSink frame);
  ~H265Video();
  // The screen's thread: an fd that is readable once a new picture is in (eventfd), and the newest one (its gpu; its
  // times: the first and the last of its packets in, and decoded); false: none new since the last take
  int fd() const { return _efd; }
  bool take(Field &into);
  struct Stats {
    now::DepayStats in;         // packets, frames, damaged ones
    uint64_t mended = 0;        // of the damaged ones: made valid for the decoder (slice_repair.h) ...
    uint64_t unmended = 0;      // ... and those it got as they came, which are not
    uint64_t bytes = 0;         // of the frames
    uint64_t pictures = 0;      // decoded
    uint64_t reopened = 0;      // the decoder, after an error
    double t_picture = 0;       // when it came (system clock)
  };
  Stats stats() const;

private:
  struct Times {
    double first = 0, last = 0;
    bool hidden = false; // its picture is not shown: it is there for the next one to refer to
  };
  void receive();
  bool open(std::string &why);
  void close();
  void push(const now::AccessUnit &au, Times t);
  bool push_one(const now::AccessUnit &au, Times t, std::string &why);
  void picture(GstAppSink *sink); // (GStreamer's thread)
  void picture(std::shared_ptr<GpuFrame> f, uint64_t n); // (the decoder's thread; n: its frame's number)

  int _sock = -1, _efd = -1;
  now::H265Depay::AudioSink _sound;
  FrameSink _frame;
  std::string _decode; // the decoder's part of the pipeline; "": MPP decodes, without one
  GstElement *_pipe = nullptr, *_src = nullptr;
  std::shared_ptr<MppDecoder> _mpp;
  now::AccessUnit _params;   // the newest frame with the stream's parameters: a decoder opened anew needs one
  double _retry_at = 0;      // the decoder, failed: not before (this and what follows by steady_s())
  std::string _error;        // ... and why
  double _waiting_since = 0; // frames that can be decoded go in since, and none has come out
  mutable std::mutex _m;     // what follows
  double _out_at = 0;        // the last picture came out
  uint64_t _pushed = 0;
  Times _times[64]; // of the frames pushed, by number (carried through as the buffer's time stamp)
  std::shared_ptr<GpuFrame> _newest;
  Times _newest_t;
  bool _new = false;
  Stats _st;
  std::atomic<bool> _stop{false};
  std::thread _thread;
};

} // namespace fpv
