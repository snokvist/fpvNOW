// SPDX-License-Identifier: GPL-2.0-only
// shot FILE.ppm: what the board's screen shows now, whatever program shows it (root): the first layer that is on, before the scaling.
#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <xf86drm.h>
#include <xf86drmMode.h>

#include <cstdint>
#include <cstdio>
#include <vector>

int main(int argc, char **argv) {
  const int fd = open("/dev/dri/card0", O_RDWR);
  drmSetClientCap(fd, DRM_CLIENT_CAP_UNIVERSAL_PLANES, 1);
  drmModePlaneRes *all = drmModeGetPlaneResources(fd);
  for (uint32_t i = 0; argc > 1 && all && i < all->count_planes; i++) {
    drmModePlane *p = drmModeGetPlane(fd, all->planes[i]);
    drmModeFB2 *f = p && p->fb_id ? drmModeGetFB2(fd, p->fb_id) : nullptr;
    if (!f)
      continue;
    drm_mode_map_dumb m{};
    m.handle = f->handles[0];
    void *a = ioctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &m) ? MAP_FAILED : mmap(nullptr, static_cast<size_t>(f->pitches[0]) * f->height, PROT_READ, MAP_SHARED, fd, static_cast<off_t>(m.offset));
    std::printf("%ux%u, format %.4s, modifier %llx\n", f->width, f->height, reinterpret_cast<const char *>(&f->pixel_format), static_cast<unsigned long long>(f->modifier));
    if (a == MAP_FAILED)
      return std::perror("map"), 1;
    const bool bgr = (f->pixel_format & 0xff) == 'X' && (f->pixel_format >> 8 & 0xff) == 'R'; // (XR24: blue first)
    std::vector<uint8_t> o;
    for (uint32_t y = 0; y < f->height; y++)
      for (uint32_t x = 0; x < f->width; x++) {
        const uint8_t *q = static_cast<const uint8_t *>(a) + y * f->pitches[0] + 4 * x;
        o.push_back(q[bgr ? 2 : 0]), o.push_back(q[1]), o.push_back(q[bgr ? 0 : 2]);
      }
    FILE *w = std::fopen(argv[1], "wb");
    std::fprintf(w, "P6\n%u %u\n255\n", f->width, f->height);
    std::fwrite(o.data(), 1, o.size(), w);
    return std::fclose(w);
  }
  return std::fprintf(stderr, "nothing is on the screen\n"), 1;
}
