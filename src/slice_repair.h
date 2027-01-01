// SPDX-License-Identifier: GPL-2.0-or-later
// Pictures with a loss, made whole before a decoder gets them. The camera sends each picture as some slices, rows of it that a decoder takes
// one by one, and H265Depay leaves out every slice that did not come whole. A picture with slices missing is not valid H.265: each decoder
// shows something of its own in those rows, and one of them (Rockchip's) begins anew. So here
// - each missing slice is written as "all skipped": every block as it is in the picture before. Its header is that of a slice of the same
//   picture that did come;
// - a picture that was lost whole, and that the next one refers to, is made the same way, all of it, and goes to the decoder ahead of that one;
// - a keyframe with slices missing becomes a picture like any other, under the keyframe's number: its own slices as they came, the made
//   ones beside them (in a keyframe no slice may refer to a picture before).
// What a decoder gets then has all its slices and all it refers to, and decodes the same in every decoder. Nothing is added to the delay.
// One thing a strict reader of the standard would still name, where a picture stands for a keyframe: the pictures' numbers begin at 0
// again without a keyframe, so a number comes twice in one sequence (no decoder tried minds: the older picture of that number is long gone).
// The method and the arithmetic coder's tables are waybeam-link's (core/src/hevc_conceal.cpp, 4808d06, GPL-2.0-or-later), cut down to what one
// camera needs: its encoder's kind of stream is taken, every other kind is handed on as it came (slice_repair.cpp says which).
// Pure code: no I/O, no clock.
#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace fpv {

class SliceRepair {
public:
  SliceRepair();
  ~SliceRepair();
  enum class Done {
    Whole,  // nothing was missing, or it has no loss
    Mended, // it is valid now
    Broken, // it is as it came, with nothing before it, and not valid: why()
  };
  // frame: as H265Depay gives it (Annex B: 00 00 00 01 before each whole NAL unit); damaged: it has a loss, or there was one before it.
  // One without is never changed (but counts as one with, after a frame with a loss that had nothing of a picture left).
  // before: gets the picture that is to be decoded ahead of it, made in place of a lost one; none: empty
  Done take(std::vector<uint8_t> &frame, bool damaged, std::vector<uint8_t> &before);
  const char *why() const { return _why; } // of the last Broken

  struct Sps { // (of the sequence parameter set, what is needed)
    uint32_t id = 0, width = 0, height = 0, poc_bits = 0, min_block = 0, ctb = 0; // (min_block, ctb: log2 of their sides)
    bool sao = false, long_term = false, motion_before = false;
    uint32_t across() const { return (width + (1u << ctb) - 1) >> ctb; } // CTBs in a row
    uint32_t ctbs() const { return across() * ((height + (1u << ctb) - 1) >> ctb); }
    unsigned address_bits() const { // of slice_segment_address
      unsigned bits = 0;
      while (1u << bits < ctbs())
        bits++;
      return bits;
    }
  };
  struct Pps {
    uint32_t id = 0, sps = 0, refs = 1;
    int qp = 26;
    bool start_choice = false, chroma_offsets = false, across_slices = false, deblock_choice = false, deblock_off = false, extension = false;
  };

private:
  struct Slice {
    size_t code, at, end; // in the frame: its start code, and itself
    uint32_t address;     // its first CTB
  };
  struct Header;
  struct Other { // a made picture of its own: its number, and that of the one it is the same as
    uint32_t poc, ref;
  };
  void make(const Header &like, uint32_t from, uint32_t to, std::vector<uint8_t> &out, const Other *other = nullptr);
  void turn(const uint8_t *unit, size_t size, const Header &h, const Other &other, std::vector<uint8_t> &out);
  void forget();
  Done broken(const char *why) { return _why = why, Done::Broken; }

  Sps _sps;
  Pps _pps;
  std::vector<uint8_t> _sps_unit, _pps_unit; // the NAL units they are of
  bool _has_sps = false, _has_pps = false;   // ... and they are of a kind that is taken
  std::vector<uint32_t> _layout; // where the slices of every whole picture began; none: not known
  bool _mixed = false;           // ... and not to be: they began otherwise in one than in another
  bool _gone = false;            // the last frame had a loss and nothing of a picture
  std::vector<uint32_t> _held;   // the pictures a decoder can refer to after the last one handed on, by slice_pic_order_cnt_lsb, the newest last; none: not known
  std::unique_ptr<Header> _like; // the newest P slice's header: what a picture is made like
  const char *_why = "";
  std::vector<Slice> _slices;    // (the three: kept for their memory)
  std::vector<uint8_t> _out, _slice;
};

} // namespace fpv
