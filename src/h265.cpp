// SPDX-License-Identifier: GPL-2.0-only
// The pipeline and its two tricks (the layouts vapostproc offers, the video meta) are now-studio's (src/decoder.cpp there).
#include "h265.h"

#include <gst/allocators/gstdmabuf.h>
#include <gst/app/gstappsink.h>
#include <gst/app/gstappsrc.h>
#include <gst/gst.h>
#include <gst/video/video.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <cerrno>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <stdexcept>
#include <vector>

#include "decode.h"
#ifdef FPVNOW_MPP
#include "mpp.h"
#endif

namespace fpv {
namespace {

constexpr double kStallS = 3; // frames go in and no picture has come for this long: the decoder anew
constexpr uint64_t kNoNumber = ~0ull; // (a picture that does not say which frame it is of)

// The decoder's part of the pipeline: VA-API to BGRX dmabufs, in the layouts vapostproc offers for them. "": MPP decodes
std::string find_decoder() {
#ifdef FPVNOW_MPP
  if (MppDecoder::there())
    return "";
#endif
  const bool both = find_element("vah265dec") && find_element("vapostproc");
  GstElementFactory *post = gst_element_factory_find("vapostproc");
  std::string layouts;
  for (const GList *l = post ? gst_element_factory_get_static_pad_templates(post) : nullptr; l; l = l->next) {
    const auto *t = static_cast<const GstStaticPadTemplate *>(l->data);
    if (t->direction != GST_PAD_SRC)
      continue;
    GstCaps *caps = gst_static_caps_get(const_cast<GstStaticCaps *>(&t->static_caps));
    for (guint i = 0; i < gst_caps_get_size(caps); i++) {
      if (!gst_caps_features_contains(gst_caps_get_features(caps, i), GST_CAPS_FEATURE_MEMORY_DMABUF))
        continue;
      const auto add = [&](const GValue *f) {
        if (f && G_VALUE_HOLDS_STRING(f) && std::strncmp(g_value_get_string(f), "XR24:", 5) == 0)
          layouts += (layouts.empty() ? "" : ",") + std::string(g_value_get_string(f));
      };
      const GValue *v = gst_structure_get_value(gst_caps_get_structure(caps, i), "drm-format"); // (one, or a list)
      if (v && GST_VALUE_HOLDS_LIST(v))
        for (guint k = 0; k < gst_value_list_get_size(v); k++)
          add(gst_value_list_get_value(v, k));
      else
        add(v);
    }
    gst_caps_unref(caps);
  }
  if (post)
    gst_object_unref(post);
  if (!both)
    throw std::runtime_error("No H.265 decoder: GStreamer's VA-API plugin (libgstva.so) or a VA-API driver is missing");
  if (layouts.empty())
    throw std::runtime_error("the VA-API driver gives no BGRX GPU buffers");
  return "vah265dec max-errors=-1 ! vapostproc ! video/x-raw(memory:DMABuf),format=DMA_DRM,drm-format={" + layouts + "}";
}

} // namespace

bool find_element(const char *name) {
  GError *e = nullptr;
  if (!gst_init_check(nullptr, nullptr, &e)) {
    const std::string why = e ? e->message : "?";
    g_clear_error(&e);
    throw std::runtime_error("GStreamer: " + why);
  }
  GstElementFactory *f = gst_element_factory_find(name);
  if (!f) {
    std::error_code ec;
    const auto dir = std::filesystem::read_symlink("/proc/self/exe", ec).parent_path() / "gst";
    if (!ec && std::filesystem::exists(dir, ec))
      gst_registry_scan_path(gst_registry_get(), dir.c_str());
    f = gst_element_factory_find(name);
  }
  if (f)
    gst_object_unref(f);
  return f != nullptr;
}

std::string bus_error(GstElement *pipe, double wait_s) {
  GstBus *bus = gst_element_get_bus(pipe);
  std::string why;
  GstMessage *m = gst_bus_timed_pop_filtered(bus, static_cast<GstClockTime>(wait_s * GST_SECOND), static_cast<GstMessageType>(GST_MESSAGE_ERROR | (wait_s > 0 ? GST_MESSAGE_EOS : 0)));
  if (m && GST_MESSAGE_TYPE(m) == GST_MESSAGE_ERROR) {
    GError *e = nullptr;
    gst_message_parse_error(m, &e, nullptr);
    why = std::string(GST_OBJECT_NAME(GST_MESSAGE_SRC(m))) + ": " + (e ? e->message : "error");
    g_clear_error(&e);
  } else if (!m && wait_s > 0) {
    why = "it took too long";
  }
  if (m)
    gst_message_unref(m);
  gst_object_unref(bus);
  return why;
}

int bind_datagrams(const std::string &name) {
  sockaddr_un a{};
  if (name.size() < 2 || name[0] != '@' || name.size() >= sizeof a.sun_path)
    throw std::runtime_error("socket " + name + ": want @name");
  a.sun_family = AF_UNIX;
  std::memcpy(a.sun_path + 1, name.data() + 1, name.size() - 1); // (abstract: a leading NUL)
  const int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
  if (fd < 0 || bind(fd, reinterpret_cast<sockaddr *>(&a), static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + name.size())) != 0) {
    const std::string why = std::strerror(errno);
    if (fd >= 0)
      ::close(fd);
    throw std::runtime_error("socket " + name + ": " + why);
  }
  const int room = 4 << 20;
  setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &room, sizeof room);
  return fd;
}

H265Video::H265Video(const std::string &in, now::H265Depay::AudioSink sound, FrameSink frame) : _sound(std::move(sound)), _frame(std::move(frame)), _decode(find_decoder()) {
  _sock = bind_datagrams(in);
  const timeval tv{0, 100000}; // (the thread looks at _stop this often)
  setsockopt(_sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
  _efd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
  if (std::string why; !open(why)) {
    ::close(_sock);
    ::close(_efd);
    throw std::runtime_error("H.265 decoder: " + why);
  }
  _thread = std::thread(&H265Video::receive, this);
}

H265Video::~H265Video() {
  _stop = true;
  _thread.join();
  close();
  _newest.reset();
  ::close(_sock);
  ::close(_efd);
}

bool H265Video::take(Field &into) {
  uint64_t n;
  (void)!read(_efd, &n, sizeof n);
  std::lock_guard l(_m);
  if (!_new)
    return false;
  _new = false;
  into.gpu = std::move(_newest);
  into.width = into.gpu->width, into.height = into.gpu->height;
  into.t_first = _newest_t.first, into.t_last = _newest_t.last, into.t_decoded = _st.t_picture;
  into.q.clear();
  into.seq = _st.pictures;
  return true;
}

H265Video::Stats H265Video::stats() const {
  std::lock_guard l(_m);
  return _st;
}

bool H265Video::open(std::string &why) {
  _waiting_since = 0;
#ifdef FPVNOW_MPP
  if (_decode.empty()) {
    _mpp = MppDecoder::open([this](std::shared_ptr<GpuFrame> f, uint64_t n) { picture(std::move(f), n); }, why);
    return _mpp != nullptr;
  }
#endif
  GError *e = nullptr;
  // (every picture at once, as the decoder gives it; frames waiting for a decoder that is behind: the oldest dropped)
  _pipe = gst_parse_launch(("appsrc name=src is-live=true format=time do-timestamp=false block=false max-bytes=0 max-buffers=16 "
                            "leaky-type=downstream caps=video/x-h265,stream-format=byte-stream,alignment=au ! h265parse ! " +
                            _decode + " ! appsink name=sink sync=false max-buffers=4 drop=false")
                               .c_str(),
                           &e);
  if (e || !_pipe) {
    why = e ? e->message : "no pipeline";
    g_clear_error(&e);
    if (_pipe)
      gst_object_unref(_pipe);
    _pipe = nullptr;
    return false;
  }
  GstElement *sink = gst_bin_get_by_name(GST_BIN(_pipe), "sink");
  GstAppSinkCallbacks cb{};
  cb.new_sample = [](GstAppSink *s, gpointer self) {
    static_cast<H265Video *>(self)->picture(s);
    return GST_FLOW_OK;
  };
  gst_app_sink_set_callbacks(GST_APP_SINK(sink), &cb, this, nullptr);
  // GPU buffers go only to a consumer that says it takes their offsets and strides (GstVideoMeta); appsink does not
  GstPad *pad = gst_element_get_static_pad(sink, "sink");
  gst_pad_add_probe(
      pad, GST_PAD_PROBE_TYPE_QUERY_DOWNSTREAM,
      [](GstPad *, GstPadProbeInfo *info, gpointer) {
        GstQuery *q = GST_PAD_PROBE_INFO_QUERY(info);
        if (GST_QUERY_TYPE(q) == GST_QUERY_ALLOCATION)
          gst_query_add_allocation_meta(q, GST_VIDEO_META_API_TYPE, nullptr);
        return GST_PAD_PROBE_OK;
      },
      nullptr, nullptr);
  gst_object_unref(pad);
  gst_object_unref(sink);
  _src = gst_bin_get_by_name(GST_BIN(_pipe), "src");
  if (gst_element_set_state(_pipe, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE) {
    why = bus_error(_pipe);
    if (why.empty())
      why = "it did not start";
    close();
    return false;
  }
  return true;
}

void H265Video::close() {
  _mpp.reset(); // (waits for its thread, too)
  if (!_pipe)
    return;
  gst_element_set_state(_pipe, GST_STATE_NULL); // (waits for its threads: no picture() after)
  gst_object_unref(_src);
  gst_object_unref(_pipe);
  _pipe = _src = nullptr;
}

void H265Video::receive() {
  raise_priority();
  double first = 0, was = 0; // the frame under way: its first packet; the one before: when it was in
  SliceRepair repair;
  now::AccessUnit ahead;         // a picture made in place of one that was lost whole: it goes before the frame that refers to it
  const char *refused = nullptr; // why the last frame with a loss stayed as it came
  now::H265Depay depay([&](now::AccessUnit &&au) {
    const double now = now_s();
    const Times t{first > 0 ? first : now, now}; // (0: one packet ended two frames)
    const SliceRepair::Done done = repair.take(au.data, au.damaged, ahead.data);
    if (done == SliceRepair::Done::Broken && refused != repair.why()) // (once for each reason: they come in runs)
      std::fprintf(stderr, "H.265: a frame with a loss goes to the decoder as it came: %s\n", refused = repair.why());
    if (!ahead.data.empty()) // (for the decoder, and a recording's: not for the eye, it is an older picture once more)
      push(ahead, {.hidden = true}), _frame(ahead, (was + now) / 2);
    push(au, t);
    first = 0, was = now;
    _frame(au, now);
    std::lock_guard l(_m);
    _st.mended += done == SliceRepair::Done::Mended, _st.unmended += done == SliceRepair::Done::Broken;
    _st.bytes += au.data.size();
    if (!au.sps.empty() && (!au.damaged || au.sps != _params.sps)) // (one with a loss may be a made one, which a new decoder cannot begin with)
      _params = std::move(au);
  }, _sound);
  std::vector<uint8_t> buf(65536);
  while (!_stop) {
    const ssize_t n = recv(_sock, buf.data(), buf.size(), 0);
    if (n <= 0)
      continue;
    if (first == 0 && !(n > 1 && (buf[1] & 0x7F) == now::H265Depay::kAudioPt)) // (sound comes between two frames, too)
      first = now_s();
    depay.push(buf.data(), static_cast<size_t>(n));
    std::lock_guard l(_m);
    _st.in = depay.stats();
  }
}

// A frame to the decoder; one that has failed is opened anew (at most once a second), from the newest parameters
void H265Video::push(const now::AccessUnit &au, Times t) {
  std::string why;
  if ((_pipe || _mpp) && push_one(au, t, why))
    return;
  close();
  if (!why.empty())
    _error = why;
  const double now = steady_s(); // (not the frames' times: the system clock can be set)
  if (now < _retry_at)
    return;
  _retry_at = now + 1; // (an error shows only at the next frame: this bounds those that opened well too)
  const bool ok = open(why) && (!au.sps.empty() || _params.data.empty() || push_one(_params, t, why)) && push_one(au, t, why);
  if (!ok)
    close(), _error = why;
  std::fprintf(stderr, "H.265 decoder: %s; %s\n", _error.c_str(), ok ? "opened again" : "not open");
  std::lock_guard l(_m);
  _st.reopened += ok;
}

bool H265Video::push_one(const now::AccessUnit &au, Times t, std::string &why) {
  if (_pipe && !(why = bus_error(_pipe)).empty())
    return false;
  uint64_t n;
  const double now = steady_s();
  {
    std::lock_guard l(_m);
    if (_out_at > _waiting_since)
      _waiting_since = 0;
    if (_waiting_since > 0 && now - _waiting_since > kStallS)
      return why = "no picture for 3 s while video came in", false;
    n = _pushed++;
    _times[n % std::size(_times)] = t;
  }
  if (_waiting_since == 0 && !au.sps.empty()) // (before its parameters nothing can come)
    _waiting_since = now;
#ifdef FPVNOW_MPP
  if (_mpp)
    return _mpp->put(au.data.data(), au.data.size(), n, why);
#endif
  GstBuffer *b = gst_buffer_new_memdup(au.data.data(), au.data.size());
  GST_BUFFER_PTS(b) = GST_BUFFER_DTS(b) = n * GST_MSECOND;
  if (gst_app_src_push_buffer(GST_APP_SRC(_src), b) != GST_FLOW_OK)
    return why = "it refused a frame", false;
  return true;
}

void H265Video::picture(GstAppSink *sink) {
  GstSample *s = gst_app_sink_pull_sample(sink);
  if (!s)
    return;
  GstBuffer *buf = gst_sample_get_buffer(s);
  GstMemory *mem = buf && gst_buffer_n_memory(buf) == 1 ? gst_buffer_peek_memory(buf, 0) : nullptr;
  const GstVideoMeta *vm = buf ? gst_buffer_get_video_meta(buf) : nullptr;
  const char *layout = gst_structure_get_string(gst_caps_get_structure(gst_sample_get_caps(s), 0), "drm-format");
  guint64 modifier = 0;
  if (!mem || !gst_is_dmabuf_memory(mem) || !vm || vm->n_planes != 1 || !layout ||
      gst_video_dma_drm_fourcc_from_string(layout, &modifier) != GST_MAKE_FOURCC('X', 'R', '2', '4')) {
    gst_sample_unref(s); // (not as asked for: the stall says so)
    return;
  }
  auto f = std::make_shared<GpuFrame>();
  f->fd = gst_dmabuf_memory_get_fd(mem);
  f->width = static_cast<int>(vm->width), f->height = static_cast<int>(vm->height);
  f->stride = static_cast<uint32_t>(vm->stride[0]), f->offset = static_cast<uint32_t>(vm->offset[0]);
  f->modifier = modifier;
  f->hold.reset(gst_buffer_ref(buf), [](void *b) { gst_buffer_unref(static_cast<GstBuffer *>(b)); });
  const GstClockTime pts = GST_BUFFER_PTS(buf);
  gst_sample_unref(s);
  picture(std::move(f), pts == GST_CLOCK_TIME_NONE ? kNoNumber : pts / GST_MSECOND);
}

void H265Video::picture(std::shared_ptr<GpuFrame> f, uint64_t n) {
  {
    std::lock_guard l(_m);
    const Times t = n == kNoNumber ? Times{} : _times[n % std::size(_times)];
    _out_at = steady_s();
    if (t.hidden)
      return;
    _newest_t = t;
    _newest.swap(f); // (the one before, never shown: freed below, without the lock)
    _new = true;
    _st.pictures++;
    _st.t_picture = now_s();
  }
  const uint64_t one = 1;
  (void)!write(_efd, &one, sizeof one);
}

} // namespace fpv
