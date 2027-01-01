// SPDX-License-Identifier: GPL-2.0-only
// A recording in place of a camera: plays an H.265 file (Annex B: ffmpeg -i IN -c copy -bsf:v hevc_mp4toannexb OUT.h265) to fpvnow --video-in @NAME, in RTP
// packets as now_link hands them out, round and round.
//   play_h265 FILE RATE @NAME [--from N: joined at picture N, with no keyframe] [--lose P: so many of 100 packets] [--seconds S]
// Build: g++ -std=c++20 -O2 tools/play_h265.cpp -o play_h265
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <random>
#include <span>
#include <string>
#include <thread>
#include <vector>

using Nal = std::span<const uint8_t>;
static int type(const Nal &n) { return n[0] >> 1 & 0x3f; }

int main(int argc, char **argv) {
  if (argc < 4 || argv[3][0] != '@')
    return std::fprintf(stderr, "usage: play_h265 FILE RATE @NAME [--from N] [--lose P] [--seconds S]\n"), 2;
  size_t from = 0;
  double lose = 0, seconds = 1e9;
  for (int i = 4; i + 1 < argc; i += 2) {
    const std::string a = argv[i];
    (a == "--from" ? void(from = std::strtoul(argv[i + 1], nullptr, 10)) : a == "--lose" ? void(lose = std::atof(argv[i + 1]) / 100) : void(seconds = std::atof(argv[i + 1])));
  }
  std::ifstream in(argv[1], std::ios::binary);
  const std::vector<uint8_t> file(std::istreambuf_iterator<char>(in), {});
  std::vector<Nal> nals;
  size_t start = 0;
  for (size_t i = 0; i + 3 <= file.size() || start; i++) {
    const bool end = i + 3 > file.size(), code = !end && !file[i] && !file[i + 1] && file[i + 2] == 1;
    if (!end && !code)
      continue;
    size_t last = end ? file.size() : i;
    while (start && last > start && !file[last - 1]) // (the zeros before the next one's start)
      last--;
    if (start && last > start + 2)
      nals.push_back(Nal(file).subspan(start, last - start));
    if (end)
      break;
    start = i + 3, i += 2;
  }
  std::vector<std::vector<Nal>> pictures; // a picture ends before the next one's first slice, or what stands before that
  bool sliced = true;
  for (const Nal &n : nals) {
    const bool slice = type(n) < 32, first = slice && n[2] & 0x80;
    if (sliced && (first || (!slice && type(n) != 40))) // (40: an SEI after the picture)
      pictures.emplace_back(), sliced = false;
    if (!pictures.empty())
      pictures.back().push_back(n);
    sliced |= slice;
  }
  const double rate = std::atof(argv[2]);
  if (pictures.size() <= from || rate <= 0)
    return std::fprintf(stderr, "%s: %zu pictures\n", argv[1], pictures.size()), 1;
  std::vector<Nal> first; // joined later: the stream's parameters before it
  for (size_t i = 0; i < from; i++)
    for (const Nal &n : pictures[i])
      if (type(n) >= 32 && type(n) <= 34)
        std::erase_if(first, [&](const Nal &o) { return type(o) == type(n); }), first.push_back(n);
  first.insert(first.end(), pictures[from].begin(), pictures[from].end());

  const int s = socket(AF_UNIX, SOCK_DGRAM, 0);
  sockaddr_un to{};
  to.sun_family = AF_UNIX;
  const std::string name = argv[3];
  std::memcpy(to.sun_path + 1, name.data() + 1, std::min(name.size() - 1, sizeof to.sun_path - 1));
  const auto length = static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + name.size());
  std::minstd_rand dice;
  uint16_t seq = 0;
  uint32_t ts = 0;
  uint64_t sent = 0, lost = 0, refused = 0;
  const auto packet = [&](std::initializer_list<uint8_t> head, Nal body, bool last) {
    std::vector<uint8_t> p{0x80, static_cast<uint8_t>(97 | (last ? 0x80 : 0)), static_cast<uint8_t>(seq >> 8), static_cast<uint8_t>(seq), static_cast<uint8_t>(ts >> 24), static_cast<uint8_t>(ts >> 16),
                           static_cast<uint8_t>(ts >> 8), static_cast<uint8_t>(ts), 0, 0, 0, 1};
    seq++;
    p.insert(p.end(), head), p.insert(p.end(), body.begin(), body.end());
    if (lose > 0 && std::uniform_real_distribution<>()(dice) < lose)
      lost++;
    else if (sendto(s, p.data(), p.size(), 0, reinterpret_cast<const sockaddr *>(&to), length) < 0) // (fpvNOW is not there)
      refused++;
    else
      sent++;
  };
  std::printf("%zu pictures at %g a second, from picture %zu (%s)\n", pictures.size(), rate, from, type(first.back()) >= 16 && type(first.back()) < 24 ? "a keyframe" : "no keyframe");
  std::fflush(stdout);
  constexpr size_t kMost = 1300;
  const auto began = std::chrono::steady_clock::now();
  for (uint64_t n = 0; static_cast<double>(n) / rate < seconds; n++) {
    std::this_thread::sleep_until(began + std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::duration<double>(static_cast<double>(n) / rate)));
    const std::vector<Nal> &pic = n ? pictures[(from + n) % pictures.size()] : first;
    for (const Nal &nal : pic) {
      const bool end = &nal == &pic.back();
      if (nal.size() <= kMost) {
        packet({}, nal, end);
        continue;
      }
      const uint8_t h0 = static_cast<uint8_t>((nal[0] & 0x81) | 49 << 1), h1 = nal[1], t = static_cast<uint8_t>(type(nal)); // (in parts)
      for (size_t at = 2; at < nal.size(); at += kMost) {
        const bool over = at + kMost >= nal.size();
        packet({h0, h1, static_cast<uint8_t>(t | (at == 2 ? 0x80 : 0) | (over ? 0x40 : 0))}, nal.subspan(at, std::min(kMost, nal.size() - at)), end && over);
      }
    }
    ts += static_cast<uint32_t>(90000 / rate);
  }
  std::printf("sent %llu packets, left out %llu, not taken %llu\n", static_cast<unsigned long long>(sent), static_cast<unsigned long long>(lost), static_cast<unsigned long long>(refused));
}
