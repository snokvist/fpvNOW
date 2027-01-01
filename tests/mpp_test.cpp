// SPDX-License-Identifier: GPL-2.0-only
// Digital video by Rockchip's MPP (src/mpp.cpp in src/h265.cpp) with a stand-in for its library (fake_mpp.cpp): packets in at the socket,
// pictures out as the display wants them, without a keyframe; the newest wins; a buffer stays the display's while it is held, also past the
// decoder's end; another size; a decoder that gives nothing any more is opened anew.
#include <dlfcn.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <chrono>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "../src/decode.h"
#include "../src/h265.h"
#include "../src/mpp.h"

namespace fpv {
double now_s() { return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count(); }
double steady_s() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
const char *raise_priority() { return ""; }
} // namespace fpv

namespace {

int g_fail = 0;
void check(bool ok, const std::string &what) {
  std::printf("%s %s\n", ok ? "ok  " : "FAIL", what.c_str());
  g_fail += !ok;
}

enum { Decoders, Frames, Buffers, Groups };
int live(int what) {
  static const auto f = reinterpret_cast<int (*)(int)>(dlsym(dlopen(FPVNOW_MPP_LIBRARY, RTLD_NOW), "fake_live"));
  return f(what);
}

const std::string kSocket = "@fpvnow-mpp-test-" + std::to_string(getpid());

class Camera {
public:
  Camera() : _s(socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0)) {
    _to.sun_family = AF_UNIX;
    std::memcpy(_to.sun_path + 1, kSocket.data() + 1, kSocket.size() - 1);
  }
  ~Camera() { close(_s); }
  void frame(int w, int h, char what = 'P', bool params = false) {
    if (params)
      packet({33 << 1, 1, 0}, false); // (an SPS: for H265Video only)
    packet({1 << 1, 1, static_cast<uint8_t>(w / 16), static_cast<uint8_t>(h / 16), static_cast<uint8_t>(what)}, true);
    _ts += 1500;
  }

private:
  int _s;
  sockaddr_un _to{};
  uint16_t _seq = 0;
  uint32_t _ts = 0;
  void packet(std::vector<uint8_t> nal, bool last) {
    std::vector<uint8_t> p{0x80, static_cast<uint8_t>(97 | (last ? 0x80 : 0)), static_cast<uint8_t>(_seq >> 8), static_cast<uint8_t>(_seq), static_cast<uint8_t>(_ts >> 24), static_cast<uint8_t>(_ts >> 16), static_cast<uint8_t>(_ts >> 8), static_cast<uint8_t>(_ts), 0, 0, 0, 1};
    _seq++;
    p.insert(p.end(), nal.begin(), nal.end());
    (void)!sendto(_s, p.data(), p.size(), 0, reinterpret_cast<sockaddr *>(&_to), static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + kSocket.size()));
  }
};

bool next(fpv::H265Video &v, fpv::Field &f, int ms = 1000) {
  pollfd p{v.fd(), POLLIN, 0};
  return poll(&p, 1, ms) > 0 && v.take(f);
}
ino_t inode(const fpv::Field &f) {
  struct stat s{};
  fstat(f.gpu->fd, &s);
  return s.st_ino;
}

} // namespace

int main() {
  check(fpv::MppDecoder::there(), "the library is found");
  fpv::Field held;
  int frames = 0;
  {
    fpv::H265Video v(kSocket, [](const uint8_t *, size_t, uint16_t, uint32_t) {}, [&](const now::AccessUnit &, double) { frames++; });
    Camera c;
    fpv::Field f;
    const double t = fpv::now_s();
    c.frame(1920, 1072);
    check(next(v, f), "a picture, with no keyframe before it");
    check(f.width == 1920 && f.height == 1072 && f.gpu->format == fpv::kNv12 && f.gpu->stride == 1984 && f.gpu->uv_stride == 1984 && f.gpu->uv_offset == 1984 * 1080, "NV12, its lines and where its colours are, as MPP says");
    check(f.gpu->square && !f.gpu->bt601 && f.gpu->full_range, "its shape and its colours' meaning");
    check(f.t_first >= t && f.t_last >= f.t_first && f.t_decoded >= f.t_last && f.t_decoded < t + 1, "its times are its own frame's");
    // one held, as by the display: none of those after it is in the same buffer
    held = f;
    std::set<ino_t> others;
    bool all = true;
    for (int i = 0; i < 20; i++)
      c.frame(1920, 1072), all &= next(v, f), others.insert(inode(f));
    check(all && !others.contains(inode(held)), "a buffer that is held is not drawn into");
    check(others.size() <= 3, "the others come round again: " + std::to_string(others.size()));
    // nobody takes them for a while: the newest
    for (int i = 0; i < 10; i++)
      c.frame(1920, 1072), std::this_thread::sleep_for(std::chrono::milliseconds(5));
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    check(next(v, f, 0) && f.seq == 31 && !v.take(f), "the newest of several, and only that");
    f.gpu.reset();
    check(live(Frames) == 1, "none is kept beside it");
    c.frame(1280, 720);
    check(next(v, f) && f.width == 1280 && f.gpu->uv_offset == 1344 * 728, "another size");
    f.gpu.reset();
    // nothing comes out any more
    const double from = fpv::steady_s();
    bool back = false;
    while (!back && fpv::steady_s() < from + 6)
      c.frame(1280, 720, v.stats().reopened ? 'P' : 'x', true), back = next(v, f, 20);
    check(back && v.stats().reopened == 1 && fpv::steady_s() < from + 3.5, "one that gives nothing for 3 s is opened anew, at once");
    check(frames > 30 && static_cast<uint64_t>(frames) == v.stats().in.aus, "every frame went to the recorder's side");
  }
  check(live(Decoders) == 0, "every decoder is gone");
  check(held.gpu->fd >= 0 && fcntl(held.gpu->fd, F_GETFD) >= 0 && live(Frames) == 1, "a picture that is still held outlives its decoder");
  held.gpu.reset();
  check(live(Frames) == 0 && live(Buffers) == 0 && live(Groups) == 0, "and then nothing is left");
  return g_fail != 0;
}
