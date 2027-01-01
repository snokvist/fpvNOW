// SPDX-License-Identifier: GPL-2.0-only
// shot NAME: what the board's screen shows now, whatever program shows it (root): each layer that is on, before the scaling, into NAME.N.pam
// (R G B A), N from 0 in the order of the planes.
#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <xf86drm.h>
#include <xf86drmMode.h>

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

int main(int argc, char **argv) {
  const int fd = open("/dev/dri/card0", O_RDWR);
  drmSetClientCap(fd, DRM_CLIENT_CAP_UNIVERSAL_PLANES, 1);
  drmModePlaneRes *all = drmModeGetPlaneResources(fd);
  int n = 0;
  for (uint32_t i = 0; argc > 1 && all && i < all->count_planes; i++) {
    drmModePlane *p = drmModeGetPlane(fd, all->planes[i]);
    drmModeFB2 *f = p && p->fb_id ? drmModeGetFB2(fd, p->fb_id) : nullptr;
    if (!f)
      continue;
    drm_mode_map_dumb m{};
    m.handle = f->handles[0];
    const bool nv12 = f->pixel_format == 0x3231564e; // (a video decoder's: the grey, then the colours at half the size, in one buffer)
    const size_t size = static_cast<size_t>(f->offsets[nv12]) + static_cast<size_t>(f->pitches[nv12]) * f->height / (nv12 ? 2 : 1);
    void *a = ioctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &m) ? MAP_FAILED : mmap(nullptr, size, PROT_READ, MAP_SHARED, fd, static_cast<off_t>(m.offset));
    if (int prime = -1; a == MAP_FAILED && drmPrimeHandleToFD(fd, f->handles[0], DRM_CLOEXEC | DRM_RDWR, &prime) == 0) // (one that another device made)
      a = mmap(nullptr, size, PROT_READ, MAP_SHARED, prime, 0);
    std::printf("layer %d, plane %u at %d,%d: %ux%u, format %.4s, modifier %llx\n", n, p->plane_id, p->crtc_x, p->crtc_y, f->width, f->height, reinterpret_cast<const char *>(&f->pixel_format), static_cast<unsigned long long>(f->modifier));
    if (a == MAP_FAILED)
      return std::perror("map"), 1;
    const bool bgr = (f->pixel_format & 0xff) != 0 && (f->pixel_format >> 8 & 0xff) == 'R', clear = (f->pixel_format & 0xff) == 'A'; // (XR24, AR24: blue first)
    std::vector<uint8_t> o;
    for (uint32_t y = 0; y < f->height; y++)
      for (uint32_t x = 0; x < f->width; x++) {
        const uint8_t *all = static_cast<const uint8_t *>(a);
        if (nv12) { // (BT.709, 16 to 235)
          const uint8_t *c = all + f->offsets[1] + y / 2 * f->pitches[1] + x / 2 * 2;
          const double l = 1.164 * (all[f->offsets[0] + y * f->pitches[0] + x] - 16), u = c[0] - 128, v = c[1] - 128;
          for (const double k : {l + 1.793 * v, l - .213 * u - .533 * v, l + 2.112 * u, 255.0})
            o.push_back(static_cast<uint8_t>(k < 0 ? 0 : k > 255 ? 255 : k));
          continue;
        }
        const uint8_t *q = all + f->offsets[0] + y * f->pitches[0] + 4 * x;
        o.push_back(q[bgr ? 2 : 0]), o.push_back(q[1]), o.push_back(q[bgr ? 0 : 2]), o.push_back(clear ? q[3] : 255);
      }
    FILE *w = std::fopen((std::string(argv[1]) + "." + std::to_string(n++) + ".pam").c_str(), "wb");
    std::fprintf(w, "P7\nWIDTH %u\nHEIGHT %u\nDEPTH 4\nMAXVAL 255\nTUPLTYPE RGB_ALPHA\nENDHDR\n", f->width, f->height);
    std::fwrite(o.data(), 1, o.size(), w);
    std::fclose(w);
  }
  if (n)
    return 0;
  return std::fprintf(stderr, "nothing is on the screen\n"), 1;
}
