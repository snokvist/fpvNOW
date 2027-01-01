// SPDX-License-Identifier: GPL-2.0-only
// SliceRepair on a synthetic stream (slice_repair_stream.h): slices and whole pictures are taken out as the air does it, and what the decoder
// would get is looked at. Whether that is valid H.265 only a decoder can say: the bytes made here were decoded once (2027-01-01, ffmpeg's
// and VA-API: no complaint, the same pictures from both, and a made picture the same as the one before it), and their sum is
// kept here, so that a change of them is seen. After one that is meant: `slice_repair_test OUT.h265` writes them, for
// `ffmpeg -v warning -err_detect explode -i OUT.h265 -f null -`, which must say nothing.
#include <cstdio>
#include <map>
#include <random>
#include <set>
#include <string>
#include <vector>

#include "../src/slice_repair.h"
#include "slice_repair_stream.h"

using Bytes = std::vector<uint8_t>;
using Done = fpv::SliceRepair::Done;

static int bad = 0;
static void expect(bool ok, const std::string &what) {
  if (!ok)
    bad++, std::printf("WRONG: %s\n", what.c_str());
}

// The stream's pictures, each as its NAL units with their start codes (a picture begins at its parameters or at its first slice)
static std::vector<std::vector<Bytes>> pictures() {
  const Bytes d(std::begin(kBallStream), std::end(kBallStream));
  std::vector<std::vector<Bytes>> out;
  bool slices = true; // the picture so far has some
  for (size_t at = 0, next; at < d.size(); at = next) {
    for (next = at + 4; next + 4 <= d.size() && !(d[next] == 0 && d[next + 1] == 0 && d[next + 2] == 0 && d[next + 3] == 1);)
      next++;
    if (next + 4 > d.size())
      next = d.size();
    const bool slice = (d[at + 4] >> 1 & 63) < 32;
    if (slices && (!slice || d[at + 6] & 0x80)) // (first_slice_segment_in_pic_flag)
      out.emplace_back(), slices = false;
    out.back().emplace_back(d.begin() + static_cast<long>(at), d.begin() + static_cast<long>(next));
    slices |= slice;
  }
  return out;
}
static bool is_slice(const Bytes &unit) { return (unit[4] >> 1 & 63) < 32; }
static size_t count_slices(const Bytes &frame) {
  size_t n = 0;
  for (size_t i = 0; i + 5 <= frame.size(); i++)
    n += frame[i] == 0 && frame[i + 1] == 0 && frame[i + 2] == 1 && (frame[i + 3] >> 1 & 63) < 32;
  return n;
}

struct Got {
  Done done;
  Bytes frame, ahead;
  bool same; // as it came
};
// The stream with losses: for a picture, the slices that do not come (0, 1, 2), or -1: nothing of it comes
static std::map<size_t, Got> run(const std::map<size_t, std::set<int>> &lost, Bytes *all = nullptr, size_t from = 0) {
  const auto pics = pictures();
  fpv::SliceRepair repair;
  std::map<size_t, Got> got;
  bool gone = false; // the picture before did not come at all (H265Depay says it of the next one)
  for (size_t p = from; p < pics.size(); p++) {
    const auto l = lost.find(p);
    if (l != lost.end() && l->second.count(-1)) {
      gone = true;
      continue;
    }
    Bytes frame;
    int slice = 0;
    for (const Bytes &unit : pics[p])
      if (!(is_slice(unit) && l != lost.end() && l->second.count(slice++)))
        frame.insert(frame.end(), unit.begin(), unit.end());
    const Bytes came = frame;
    Got g{Done::Whole, {}, {1, 2, 3}, false};
    g.done = repair.take(frame, l != lost.end() || gone, g.ahead);
    gone = false;
    g.same = frame == came, g.frame = frame;
    if (all)
      all->insert(all->end(), g.ahead.begin(), g.ahead.end()), all->insert(all->end(), frame.begin(), frame.end());
    got[p] = std::move(g);
  }
  return got;
}

int main(int argc, char **argv) {
  const auto pics = pictures();
  expect(pics.size() == 14 && pics[6].size() == 6 && pics[7].size() == 3, "the stream: 14 pictures of 3 slices, parameters before the keyframes");

  // Nothing lost: nothing changes
  for (const auto &[p, g] : run({}))
    expect(g.done == Done::Whole && g.same && g.ahead.empty(), "whole picture " + std::to_string(p) + " is left alone");

  // Losses of every kind (keyframes are 0, 6 and 12): a slice in the middle; the first and the last; a picture; a keyframe's slice; two
  // pictures one after the other; and all of a keyframe but its parameters, of which H265Depay says nothing at the next picture
  Bytes all;
  const auto got = run({{2, {1}}, {3, {0, 2}}, {4, {-1}}, {6, {2}}, {8, {-1}}, {9, {-1}}, {12, {0, 1, 2}}}, &all);
  for (const auto &[p, g] : got) {
    const bool mended = p == 2 || p == 3 || p == 5 || p == 6 || p == 10 || p == 13, ahead = p == 5 || p == 10 || p == 13;
    expect(g.done == (mended ? Done::Mended : Done::Whole), "picture " + std::to_string(p) + (mended ? " is mended" : " is whole"));
    expect(g.ahead.empty() != ahead && (!ahead || count_slices(g.ahead) == 1), "picture " + std::to_string(p) + (ahead ? ": one made before it" : ": none made before it"));
    expect(count_slices(g.frame) == (p == 12 ? 0 : 3), "picture " + std::to_string(p) + " has its 3 slices");
    expect(g.same == (p != 2 && p != 3 && p != 6), "picture " + std::to_string(p) + ": only what lacked something is changed");
  }
  // (the slices that came are still there, as they came; a keyframe's are not: they are of another kind of picture now)
  const Bytes &kept = pics[2][2], &made = got.at(2).frame;
  expect(std::equal(kept.begin(), kept.end(), made.end() - static_cast<long>(kept.size())), "a slice that came stays as it is");
  uint64_t sum = 0xcbf29ce484222325; // (FNV-1a)
  for (const uint8_t b : all)
    sum = (sum ^ b) * 0x100000001b3;
  expect(sum == 17793875371428773951ull, "what was made is what the decoders took: " + std::to_string(all.size()) + " bytes, sum " + std::to_string(sum));
  if (argc > 1) {
    FILE *f = std::fopen(argv[1], "wb");
    expect(f && std::fwrite(all.data(), 1, all.size(), f) == all.size() && !std::fclose(f), "written");
  }

  // What cannot be made valid stays as it came, and says why: a loss before any whole picture, and in a keyframe with no picture before it
  for (const auto &[p, g] : run({{0, {1}}, {1, {0}}}))
    expect(p > 1 || (g.done == Done::Broken && g.same && g.ahead.empty()), "picture " + std::to_string(p) + " at the start stays as it came");
  expect(run({{7, {1}}}, nullptr, 7).at(7).done == Done::Broken, "a loss before the first whole picture");
  {
    fpv::SliceRepair repair;
    Bytes frame = pics[0][0], none;
    expect(repair.take(frame, true, none) == Done::Whole && repair.take(none, true, frame) == Done::Whole && frame.empty(), "frames without a picture");
  }

  // Nothing of before is counted on after parameters that differ in any byte (0: here the SPS's last), nor where the slices of whole
  // pictures lie now so, now otherwise (1: here picture 1 of two slices, as far as can be seen): a loss in picture 3 stays
  for (int which = 0; which < 2; which++) {
    fpv::SliceRepair repair;
    Done done = Done::Whole;
    for (size_t p = 0; p < 4; p++) {
      Bytes frame, ahead;
      if (which == 0 && p == 3)
        frame = pics[0][1], frame.back() ^= 0x40;
      for (size_t u = 0; u < pics[p].size(); u++)
        if (!(p == 3 && u == 1) && !(which == 1 && p == 1 && u == 1))
          frame.insert(frame.end(), pics[p][u].begin(), pics[p][u].end());
      const Bytes came = frame;
      done = repair.take(frame, p == 3, ahead);
      expect(frame == came && ahead.empty(), "nothing is made");
    }
    expect(done == Done::Broken, which ? "whole pictures of two layouts: a loss stays" : "other parameters: a loss stays");
  }

  // Another kind of stream (here: another profile) is not touched
  {
    fpv::SliceRepair repair;
    for (size_t p = 0; p < 4; p++) {
      Bytes frame, ahead;
      for (size_t u = 0; u < pics[p].size(); u++)
        if (p != 2 || u != 1)
          frame.insert(frame.end(), pics[p][u].begin(), pics[p][u].end());
      if (p == 0) // general_profile_idc, in the SPS, which is its second unit
        frame[pics[0][0].size() + 7] = static_cast<uint8_t>((frame[pics[0][0].size() + 7] & 0xE0) | 4);
      const Bytes came = frame;
      const Done done = repair.take(frame, p == 2, ahead);
      expect(done == (p == 2 ? Done::Broken : Done::Whole) && frame == came && ahead.empty(), "another profile: picture " + std::to_string(p) + " is left alone");
    }
  }

  // Bytes from the air can be anything: nothing is changed without a word, and (with the sanitizers) nothing is read or written elsewhere
  std::mt19937 g(1);
  for (int round = 0; round < 3000; round++) {
    fpv::SliceRepair repair;
    for (size_t p = g() % pics.size(), n = 0; p < pics.size() && n < 12; p++, n++) {
      Bytes frame, ahead;
      for (const Bytes &unit : pics[p])
        if (g() % 5)
          frame.insert(frame.end(), unit.begin(), unit.end());
      for (int flips = g() % 3 ? 0 : 1 + static_cast<int>(g() % 4); flips && !frame.empty(); flips--)
        frame[g() % frame.size()] ^= static_cast<uint8_t>(1u << g() % 8);
      if (g() % 9 == 0)
        frame.resize(g() % (frame.size() + 1));
      Bytes exact(frame);
      const Done done = repair.take(exact, g() % 4 != 0, ahead);
      if (done != Done::Mended && exact != frame)
        bad++;
    }
  }
  std::printf("%d wrong\n", bad);
  return bad > 0;
}
