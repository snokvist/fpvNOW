// SPDX-License-Identifier: GPL-2.0-or-later
// What is taken is the kind of stream the camera's encoder makes; every other kind is handed on as it came, by a `return false` below. So: one
// layer, profile Main or Main 10, 4:2:0, no reference picture sets in the SPS, P slices that are no parts of others, no tiles, no rows coded
// side by side, no weighted prediction, no lists in another order, one picture to refer to. Names in the comments are the standard's
// (ITU-T H.265, 7.3 and 9.3).
#include "slice_repair.h"

#include <algorithm>
#include <array>
#include <functional>
#include <optional>
#include <utility>

namespace fpv {
namespace {

using Sps = SliceRepair::Sps;
using Pps = SliceRepair::Pps;

// A NAL unit's bits after its two header bytes, without the bytes that keep start codes out of it. Past its end, or past kBytes: zeros, and
// `failed` for good
class Reader {
public:
  static constexpr size_t kBytes = 64; // (what is read of a parameter set, and a slice's header, are shorter)
  size_t pos = 0;                      // in bits
  bool failed = false;
  Reader(const uint8_t *nal, size_t size) {
    for (size_t i = 2, zeros = 0; i < size && _n < kBytes; i++) {
      if (zeros >= 2 && nal[i] == 3) {
        zeros = 0;
        continue;
      }
      zeros = nal[i] ? 0 : zeros + 1;
      _d[_n++] = nal[i];
    }
  }
  bool bit(size_t at) const { return _d[at >> 3] >> (7 - (at & 7)) & 1; } // (one that was read)
  uint32_t u(unsigned bits) {
    uint32_t v = 0;
    for (; bits; bits--, pos++) {
      if (pos >= 8 * _n)
        return failed = true, 0;
      v = v << 1 | bit(pos);
    }
    return v;
  }
  uint32_t ue() { // (Exp-Golomb)
    unsigned zeros = 0;
    while (zeros < 32 && !u(1))
      zeros++;
    if (zeros == 32)
      return failed = true, 0;
    return (1u << zeros) - 1 + u(zeros);
  }
  int se() { // ... with a sign; kept small: nothing here is large
    const uint32_t k = ue();
    return std::clamp(k & 1 ? static_cast<int>(k / 2 + 1) : -static_cast<int>(k / 2), -1000, 1000);
  }

private:
  std::array<uint8_t, kBytes> _d{};
  size_t _n = 0;
};

class Writer {
public:
  explicit Writer(std::vector<uint8_t> &to) : _d(to) { _d.clear(); }
  void bit(bool b) {
    if (!_free)
      _d.push_back(0), _free = 8;
    _d.back() = static_cast<uint8_t>(_d.back() | b << --_free);
  }
  void u(uint32_t v, unsigned bits) {
    while (bits--)
      bit(v >> bits & 1);
  }
  void ue(uint32_t v) { // (v: small)
    unsigned bits = 0;
    while ((v + 1) >> (bits + 1))
      bits++;
    u(0, bits), u(v + 1, bits + 1);
  }
  void fill() { _free = 0; } // with zeros, to a whole byte

private:
  std::vector<uint8_t> &_d;
  unsigned _free = 0; // bits of the last byte
};

bool read(const uint8_t *nal, size_t size, Sps &s) {
  Reader r(nal, size);
  r.u(4);                     // sps_video_parameter_set_id
  const bool layers = r.u(3); // sps_max_sub_layers_minus1: each more has its own figures, here and in what follows
  r.u(4);                     // sps_temporal_id_nesting_flag; general_profile_space, general_tier_flag
  const uint32_t profile = r.u(5);
  r.u(32), r.u(32), r.u(24); // (the rest of profile_tier_level for one layer)
  s = Sps{};
  s.id = r.ue();
  const uint32_t chroma = r.ue();
  s.width = r.ue(), s.height = r.ue();
  if (r.u(1)) // conformance_window_flag
    r.ue(), r.ue(), r.ue(), r.ue();
  r.ue(), r.ue(); // bit depths
  s.poc_bits = r.ue() + 4;
  r.u(1), r.ue(); // sps_sub_layer_ordering_info_present_flag, and the one layer's sps_max_dec_pic_buffering_minus1
  const bool reordered = r.ue(); // sps_max_num_reorder_pics: pictures come out in another order than they go in
  r.ue();
  s.min_block = r.ue() + 3, s.ctb = s.min_block + r.ue();
  r.ue(), r.ue(), r.ue(), r.ue();      // the transform's sizes and depths
  const bool lists = r.u(1) && r.u(1); // scaling_list_enabled_flag, sps_scaling_list_data_present_flag: lists follow
  r.u(1);                              // amp_enabled_flag
  s.sao = r.u(1);
  if (r.u(1)) // pcm_enabled_flag
    r.u(8), r.ue(), r.ue(), r.u(1);
  const bool sets = r.ue(); // num_short_term_ref_pic_sets: they follow, and a slice's header refers to them
  s.long_term = r.u(1);
  const bool sets_lt = s.long_term && r.ue(); // num_long_term_ref_pics_sps: the same
  s.motion_before = r.u(1);
  // (a picture's sides are whole smallest blocks: block() below ends on that)
  return !r.failed && !layers && (profile == 1 || profile == 2) && chroma == 1 && !reordered && !lists && !sets && !sets_lt && s.id < 16 && s.poc_bits <= 16 &&
         s.min_block >= 3 && s.ctb >= 4 && s.ctb <= 6 && s.min_block <= s.ctb && s.width && s.height && s.width <= 8192 && s.height <= 8192 &&
         s.width % (1u << s.min_block) == 0 && s.height % (1u << s.min_block) == 0;
}

bool read(const uint8_t *nal, size_t size, Pps &p) {
  Reader r(nal, size);
  p = Pps{};
  p.id = r.ue(), p.sps = r.ue();
  // dependent_slice_segments_enabled_flag, output_flag_present_flag, num_extra_slice_header_bits: each would be more in a slice's header
  bool other = r.u(5);
  r.u(1); // sign_data_hiding_enabled_flag
  p.start_choice = r.u(1);
  p.refs = r.ue() + 1;
  r.ue();
  p.qp = 26 + r.se();
  r.u(2);     // constrained_intra_pred_flag, transform_skip_enabled_flag
  if (r.u(1)) // cu_qp_delta_enabled_flag
    r.ue();
  r.se(), r.se(); // pps_cb_qp_offset, pps_cr_qp_offset
  p.chroma_offsets = r.u(1);
  other |= r.u(1); // weighted_pred_flag: a table in the header
  r.u(1);          // weighted_bipred_flag (for B slices: none is taken)
  // transquant_bypass_enabled_flag: a flag more for each block; tiles_enabled_flag, entropy_coding_sync_enabled_flag: the data in parts
  other |= r.u(3);
  p.across_slices = r.u(1);
  if (r.u(1)) { // deblocking_filter_control_present_flag
    p.deblock_choice = r.u(1), p.deblock_off = r.u(1);
    if (!p.deblock_off)
      r.se(), r.se();
  }
  other |= r.u(2); // pps_scaling_list_data_present_flag: lists follow; lists_modification_present_flag: more in the header
  other |= r.ue(); // log2_parallel_merge_level_minus2: blocks that do not see their neighbours' motion (Skipped::block counts on them)
  p.extension = r.u(1);
  other |= r.u(1); // pps_extension_present_flag: tools with more in the header
  return !r.failed && !other && p.id < 64 && p.sps < 16 && p.refs <= 15;
}

// ---- the arithmetic coder (9.3.4.3), for the three things an all-skipped slice says

// rangeTabLps (table 9-46): for each state, by the range's quarter
constexpr uint8_t kUnlikely[64][4] = {
    {128, 176, 208, 240}, {128, 167, 197, 227}, {128, 158, 187, 216}, {123, 150, 178, 205}, {116, 142, 169, 195}, {111, 135, 160, 185}, {105, 128, 152, 175}, {100, 122, 144, 166},
    {95, 116, 137, 158},  {90, 110, 130, 150},  {85, 104, 123, 142},  {81, 99, 117, 135},   {77, 94, 111, 128},   {73, 89, 105, 122},   {69, 85, 100, 116},   {66, 80, 95, 110},
    {62, 76, 90, 104},    {59, 72, 86, 99},     {56, 69, 81, 94},     {53, 65, 77, 89},     {51, 62, 73, 85},     {48, 59, 69, 80},     {46, 56, 66, 76},     {43, 53, 63, 72},
    {41, 50, 59, 69},     {39, 48, 56, 65},     {37, 45, 54, 62},     {35, 43, 51, 59},     {33, 41, 48, 56},     {32, 39, 46, 53},     {30, 37, 43, 50},     {29, 35, 41, 48},
    {27, 33, 39, 45},     {26, 31, 37, 43},     {24, 30, 35, 41},     {23, 28, 33, 39},     {22, 27, 32, 37},     {21, 26, 30, 35},     {20, 24, 29, 33},     {19, 23, 27, 31},
    {18, 22, 26, 30},     {17, 21, 25, 28},     {16, 20, 23, 27},     {15, 19, 22, 25},     {14, 18, 21, 24},     {14, 17, 20, 23},     {13, 16, 19, 22},     {12, 15, 18, 21},
    {12, 14, 17, 20},     {11, 14, 16, 19},     {11, 13, 15, 18},     {10, 12, 15, 17},     {10, 12, 14, 16},     {9, 11, 13, 15},      {9, 11, 12, 14},      {8, 10, 12, 14},
    {8, 9, 11, 13},       {7, 9, 11, 12},       {7, 9, 10, 12},       {7, 8, 10, 11},       {6, 8, 9, 11},        {6, 7, 9, 10},        {6, 7, 8, 9},         {2, 2, 2, 2}};
// transIdxLps (table 9-47): the state after the less likely value. (After the likely one: the next, up to 62)
constexpr uint8_t kAfterUnlikely[64] = {0,  0,  1,  2,  2,  4,  4,  5,  6,  7,  8,  9,  9,  11, 11, 12, 13, 13, 15, 15, 16, 16, 18, 18, 19, 19, 21, 21, 22, 22, 23, 24,
                                        24, 25, 26, 26, 27, 27, 28, 29, 29, 30, 30, 30, 31, 32, 32, 33, 33, 33, 34, 34, 35, 35, 35, 36, 36, 36, 37, 37, 37, 38, 38, 63};

struct Context {
  uint8_t state, likely;
  Context(int init, int qp) { // (9.3.2.2; init: the standard's value for a P slice with cabac_init_flag 0)
    const int slope = (init >> 4) * 5 - 45, offset = ((init & 15) << 3) - 16, pre = std::clamp(((slope * std::clamp(qp, 0, 51)) >> 4) + offset, 1, 126);
    likely = pre > 63, state = static_cast<uint8_t>(likely ? pre - 64 : 63 - pre);
  }
};

class Coder {
public:
  explicit Coder(Writer &to) : _to(to) {}
  void bin(Context &c, bool b) {
    const uint32_t unlikely = kUnlikely[c.state][_range >> 6 & 3];
    _range -= unlikely;
    if (b != c.likely) {
      _low += _range, _range = unlikely;
      if (!c.state)
        c.likely ^= 1;
      c.state = kAfterUnlikely[c.state];
    } else if (c.state < 62) {
      c.state++;
    }
    settle();
  }
  // end_of_slice_segment_flag. With 1 the coder ends, and its last bit is the one that ends the slice's data (9.3.4.3.5)
  void last(bool b) {
    _range -= 2;
    if (b)
      _low += _range, _range = 2;
    settle();
    if (b)
      put(_low >> 9 & 1), _to.u((_low >> 7 & 3) | 1, 2);
  }

private:
  void settle() {
    for (; _range < 256; _range <<= 1, _low <<= 1) {
      if (_low < 256)
        put(0);
      else if (_low >= 512)
        _low -= 512, put(1);
      else
        _low -= 256, _waiting++;
    }
  }
  void put(bool b) {
    if (!std::exchange(_first, false))
      _to.bit(b);
    for (; _waiting; _waiting--)
      _to.bit(!b);
  }
  Writer &_to;
  uint32_t _low = 0, _range = 510, _waiting = 0;
  bool _first = true;
};

// The blocks of CTBs from `from` on, all skipped and standing still. A skipped block takes its motion from a list (8.5.3.2.2): its
// neighbours' first, then that of the same place in the picture before, then none. All neighbours here stand still, so a block with one takes
// the first of the list, and one without takes the second, which is "none" with or without the entry before it (a list of two is asked for). (With the first for all of
// them, as waybeam-link has it, a whole slice moved as its first block once did: MEASURED, 5 % of the picture wrong against 1 %.)
struct Skipped {
  const Sps &sps;
  uint32_t from;
  Coder &coder;
  Context split, skip[3], second;
  Skipped(const Sps &s, uint32_t first, int qp, Coder &c) : sps(s), from(first), coder(c), split(107, qp), skip{{197, qp}, {185, qp}, {201, qp}}, second(122, qp) {}
  bool ours(uint32_t x, uint32_t y) const { return (y >> sps.ctb) * sps.across() + (x >> sps.ctb) >= from; } // (of those before: in this slice)
  void block(uint32_t x, uint32_t y, uint32_t log2) { // coding_quadtree
    const uint32_t side = 1u << log2, half = side / 2;
    if (x >= sps.width || y >= sps.height)
      return;
    if (x + side > sps.width || y + side > sps.height) { // (over the picture's edge: in four, without a word)
      block(x, y, log2 - 1), block(x + half, y, log2 - 1), block(x, y + half, log2 - 1), block(x + half, y + half, log2 - 1);
      return;
    }
    // split_cu_flag 0. Its context goes by neighbours that are split deeper, and there are none: a block is only ever split at the edge,
    // and one beside it that is as large and inside the picture is not
    if (log2 > sps.min_block)
      coder.bin(split, 0);
    const bool left = x && ours(x - 1, y), above = y && ours(x, y - 1);
    coder.bin(skip[left + above], 1); // cu_skip_flag 1; its context: how many of the two are skipped
    // merge_idx. (The neighbour above to the right counts for a whole CTB only: for a smaller block without the two it lies in the CTB above)
    coder.bin(second, !(left || above || (y && x + side < sps.width && ours(x + side, y - 1))));
  }
};

constexpr uint8_t kTrailR = 1 << 1; // a NAL unit's first byte: a slice of a picture that is no keyframe and that others may refer to

// A picture's number, and the one picture it refers to: as a long-term one, which any picture may become and stay. slice_pic_order_cnt_lsb;
// short_term_ref_pic_set_sps_flag 0, num_negative_pics 0, num_positive_pics 0, num_long_term_pics 1; poc_lsb_lt; used_by_curr_pic_lt_flag 1,
// delta_poc_msb_present_flag 0
void number(Writer &w, uint32_t poc, uint32_t ref, uint32_t bits) { w.u(poc, bits), w.u(0b011010, 6), w.u(ref, bits), w.u(0b10, 2); }

// A NAL unit onto `out`, with its start code and the bytes that keep others out of it
void put_nal(const uint8_t *header, const std::vector<uint8_t> &payload, std::vector<uint8_t> &out) {
  out.insert(out.end(), {0, 0, 0, 1, header[0], header[1]});
  int zeros = header[1] ? 0 : 1;
  for (const uint8_t b : payload) {
    if (zeros >= 2 && b <= 3)
      out.push_back(3), zeros = 0;
    out.push_back(b);
    zeros = b ? 0 : zeros + 1;
  }
}

// Where the next start code's 00 00 01 is, from `from` on; none: size
size_t start_code(const uint8_t *d, size_t size, size_t from) {
  for (size_t i = from; i + 3 <= size;) {
    if (d[i + 2] > 1)
      i += 3;
    else if (d[i + 2] == 0)
      i++;
    else if (d[i] == 0 && d[i + 1] == 0)
      return i;
    else
      i += 3;
  }
  return size;
}

} // namespace

// A slice's header (slice_segment_header)
struct SliceRepair::Header {
  Reader bits;
  uint8_t nal[2];
  uint32_t address = 0; // slice_segment_address
  bool whole = false;   // an I or a P slice, and read to its end
  bool pattern = false; // ... a P slice: others can be made like it
  // Its bits in parts, which are the same for all slices of a picture: slice_type [begin, order), the picture's number and those it refers
  // to [order, kept), the rest up to the list's length [kept, merge) and after it [merged, end)
  size_t begin = 0, order = 0, kept = 0, merge = 0, merged = 0, end = 0;
  size_t sao = ~size_t{0};     // slice_sao_luma_flag, and slice_sao_chroma_flag after it; none: ~0
  size_t start = ~size_t{0};   // cabac_init_flag
  uint32_t poc = 0;            // slice_pic_order_cnt_lsb
  uint32_t named = 0, ref = 0; // how many pictures it refers to or keeps, and (of one) which: as poc
  int qp = 0;                  // SliceQpY
  Header(const uint8_t *unit, size_t size) : bits(unit, size), nal{unit[0], unit[1]} {}
  int type() const { return nal[0] >> 1 & 63; }
  bool idr() const { return type() == 19 || type() == 20; } // (IDR_W_RADL, IDR_N_LP: the first of a new count, and it refers to none)

  // False: not understood
  bool read(const Sps &sps, const Pps &pps) {
    Reader &r = bits;
    const bool first = r.u(1); // first_slice_segment_in_pic_flag
    if (type() >= 16)
      r.u(1); // no_output_of_prior_pics_flag
    if (r.ue() != pps.id)
      return false;
    address = first ? 0 : r.u(sps.address_bits());
    if (r.failed || first != !address || address >= sps.ctbs())
      return false;
    begin = r.pos;
    const uint32_t kind = r.ue(); // slice_type: B, P, I
    if (kind != 1 && kind != 2)
      return false;
    order = kept = r.pos;
    if (!idr()) {
      const uint32_t lsb = (1u << sps.poc_bits) - 1;
      poc = r.u(sps.poc_bits);
      if (r.u(1)) // short_term_ref_pic_set_sps_flag: the SPS has none
        return false;
      const uint32_t before = r.ue(), after = r.ue(); // st_ref_pic_set: num_negative_pics, num_positive_pics
      if (before > 16 || after > 16)
        return false;
      for (uint32_t i = 0, at = poc; i < before + after; i++, r.u(1)) {
        at = i == before ? poc : at;
        at = i < before ? at - r.ue() - 1 : at + r.ue() + 1;
        ref = at & lsb;
      }
      uint32_t far = 0;
      if (sps.long_term) {
        far = r.ue(); // num_long_term_pics
        if (far > 32)
          return false;
        for (uint32_t i = 0; i < far; i++) {
          ref = r.u(sps.poc_bits), r.u(1);
          if (r.u(1)) // delta_poc_msb_present_flag
            r.ue();
        }
      }
      named = before + after + far;
      kept = r.pos;
      if (sps.motion_before)
        r.u(1); // slice_temporal_mvp_enabled_flag
    }
    bool filtered = false;
    if (sps.sao)
      sao = r.pos, filtered = r.u(2);
    uint32_t fewer = 0;
    if (kind == 1) {
      // num_ref_idx_active_override_flag, num_ref_idx_l0_active_minus1: its blocks choose from one picture, so that "none" in Skipped's
      // list is of that one (and no collocated_ref_idx follows)
      if (r.u(1) ? r.ue() != 0 : pps.refs != 1)
        return false;
      if (pps.start_choice)
        start = r.pos, r.u(1);
      merge = r.pos;
      fewer = r.ue(); // five_minus_max_num_merge_cand
      merged = r.pos;
    }
    qp = pps.qp + r.se(); // slice_qp_delta
    if (pps.chroma_offsets)
      r.se(), r.se();
    bool off = pps.deblock_off;
    if (pps.deblock_choice && r.u(1)) { // deblocking_filter_override_flag
      off = r.u(1);
      if (!off)
        r.se(), r.se();
    }
    if (pps.across_slices && (filtered || !off)) {
      r.u(1);  // slice_loop_filter_across_slices_enabled_flag
      if (off) // (it is there for the SAO alone, which a made slice has not)
        return false;
    }
    if (pps.extension) {
      const uint32_t bytes = r.ue(); // slice_segment_header_extension_length
      if (bytes > Reader::kBytes)
        return false;
      for (uint32_t i = 0; i < bytes; i++)
        r.u(8);
    }
    end = r.pos;
    bool aligned = r.u(1); // byte_alignment: a 1, and zeros to the end of the byte: the header was understood
    while (r.pos % 8)
      aligned &= !r.u(1);
    whole = !r.failed && aligned && fewer <= 4;
    pattern = whole && kind == 1 && type() < 16;
    return whole;
  }
};

SliceRepair::SliceRepair() = default;
SliceRepair::~SliceRepair() = default;

// A slice of CTBs [from, to) like the one that came, onto `out`; other: of a picture of its own
void SliceRepair::make(const Header &like, uint32_t from, uint32_t to, std::vector<uint8_t> &out, const Other *other) {
  Writer w(_slice);
  w.bit(!from), w.ue(_pps.id); // first_slice_segment_in_pic_flag, slice_pic_parameter_set_id
  if (from)
    w.u(from, _sps.address_bits());
  // (without SAO, whose figures would follow for each CTB, and with the coder's states as the standard's first set)
  const auto same = [&](size_t a, size_t b) {
    for (size_t p = a; p < b; p++)
      w.bit(like.bits.bit(p) && p - like.sao >= 2 && p != like.start);
  };
  same(like.begin, like.order);
  other ? number(w, other->poc, other->ref, _sps.poc_bits) : same(like.order, like.kept);
  same(like.kept, like.merge);
  w.ue(3); // five_minus_max_num_merge_cand: a list of two (Skipped)
  same(like.merged, like.end);
  w.bit(1), w.fill(); // byte_alignment
  Coder coder(w);
  Skipped data(_sps, from, like.qp, coder);
  for (uint32_t ctb = from; ctb < to; ctb++) {
    data.block((ctb % _sps.across()) << _sps.ctb, (ctb / _sps.across()) << _sps.ctb, _sps.ctb);
    coder.last(ctb + 1 == to);
  }
  w.fill();
  const uint8_t nal[2] = {other ? kTrailR : like.nal[0], like.nal[1]};
  put_nal(nal, _slice, out);
}

// A keyframe's slice as it came, but as one of a picture like any other, which can have made slices beside it: with a number and a picture
// referred to, and then the same header and data
void SliceRepair::turn(const uint8_t *unit, size_t size, const Header &h, const Other &other, std::vector<uint8_t> &out) {
  Writer w(_slice);
  w.bit(!h.address), w.ue(_pps.id);
  if (h.address)
    w.u(h.address, _sps.address_bits());
  for (size_t p = h.begin; p < h.order; p++)
    w.bit(h.bits.bit(p));
  number(w, other.poc, other.ref, _sps.poc_bits);
  if (_sps.motion_before)
    w.bit(_like->bits.bit(_like->kept)); // slice_temporal_mvp_enabled_flag: as the made slices have it
  for (size_t p = h.order; p < h.end; p++)
    w.bit(h.bits.bit(p));
  w.bit(1), w.fill();
  size_t skip = h.end / 8 + 1; // the header's bytes, which the data follows
  for (size_t i = 2, zeros = 0; i < size; i++) {
    if (zeros >= 2 && unit[i] == 3) {
      zeros = 0;
      continue;
    }
    zeros = unit[i] ? 0 : zeros + 1;
    skip ? void(skip--) : _slice.push_back(unit[i]);
  }
  const uint8_t nal[2] = {kTrailR, unit[1]};
  put_nal(nal, _slice, out);
}

void SliceRepair::forget() { _layout.clear(), _held.clear(), _like.reset(), _mixed = _gone = false; }

SliceRepair::Done SliceRepair::take(std::vector<uint8_t> &frame, bool damaged, std::vector<uint8_t> &before) {
  before.clear();
  _slices.clear();
  std::optional<Header> like; // this picture's
  int type = -1;              // its slices' nal_unit_type
  bool ended = false;         // after its slices something else came
  const uint8_t *d = frame.data();
  const size_t size = frame.size();
  // each NAL unit: [at, end); with its start code, and any zeros before that: [code, end)
  for (size_t code = 0, at = start_code(d, size, 0) + 3, next, end; at < size; code = end, at = next + 3) {
    next = end = start_code(d, size, at);
    while (next < size && end > at && !d[end - 1])
      end--;
    if (at + 2 > end) // (no room for its two header bytes)
      continue;
    const int unit = d[at] >> 1 & 63;
    // (parameters other than the last ones: nothing of before holds)
    if (unit == 33 && !std::equal(_sps_unit.begin(), _sps_unit.end(), d + at, d + end))
      forget(), _sps_unit.assign(d + at, d + end), _has_sps = read(d + at, end - at, _sps);
    if (unit == 34 && !std::equal(_pps_unit.begin(), _pps_unit.end(), d + at, d + end))
      forget(), _pps_unit.assign(d + at, d + end), _has_pps = read(d + at, end - at, _pps);
    if (unit >= 32) {
      ended = !_slices.empty();
      continue;
    }
    Header h(d + at, end - at);
    if (ended || (type >= 0 && unit != type) || !_has_sps || !_has_pps || _pps.sps != _sps.id || !h.read(_sps, _pps)) {
      forget();
      return damaged ? broken("a kind of stream that is not taken") : Done::Whole;
    }
    type = unit;
    _slices.push_back({code, at, end, h.address});
    if (h.pattern && !like)
      like = h;
  }
  if (_slices.empty()) // (nothing of a picture: if by a loss, it is lost whole, and H265Depay does not say so of the next one)
    return _gone |= damaged, Done::Whole;
  damaged |= std::exchange(_gone, false);
  // what a decoder can refer to after this picture: the one it refers to, and itself unless it is of a kind that none refers to
  const bool key = type >= 16;
  size_t next = 0, made = 0; // (next: the slice of _layout that is to come)
  const auto hand_on = [&](Done done) {
    _held.clear();
    if (type == 19 || type == 20)
      _held = {0};
    else if (like && like->named == 1)
      _held.assign({like->ref}), type & 1 ? _held.push_back(like->poc) : void();
    if (like)
      _like ? void(*_like = *like) : void(_like = std::make_unique<Header>(*like));
    return done;
  };
  // How a whole picture's slices lie is taken as every picture's, as long as it is the same in every whole one (and from 0 upwards)
  if (!damaged && _layout.empty() && !_mixed)
    for (const Slice &s : _slices)
      _layout.push_back(s.address);
  const bool all = std::equal(_layout.begin(), _layout.end(), _slices.begin(), _slices.end(), [](uint32_t a, const Slice &s) { return a == s.address; });
  if (!damaged) {
    if (!all || _layout[0] != 0 || std::adjacent_find(_layout.begin(), _layout.end(), std::greater_equal<>()) != _layout.end())
      _mixed = true, _layout.clear();
    return hand_on(Done::Whole);
  }
  const Other other{0, _held.empty() ? 0 : _held.back()}; // a keyframe's number, and the newest picture there is
  const Header *pattern = key ? _like.get() : like ? &*like : nullptr;
  if (all) {
    next = _layout.size();
  } else if (key && !((type == 19 || type == 20) && pattern && _sps.long_term && other.ref)) {
    // (its slices can refer to no picture before: it would become a picture like any other, see below)
    return hand_on(broken("a keyframe with a loss, and no picture before it to refer to"));
  }
  if (!pattern)
    return hand_on(key ? Done::Whole : broken("no P slice of it came"));
  // (the picture it refers to was lost whole: see below)
  const bool lost = !key && like->named == 1 && !_held.empty() && std::find(_held.begin(), _held.end(), like->ref) == _held.end();
  if (lost && !_sps.long_term)
    return hand_on(broken("the picture it refers to was lost"));
  // The slices that did not come. A keyframe becomes a picture like any other for it, under its number, 0, by which what follows refers to it
  const auto missing = [&](size_t until) {
    for (; next < until; next++, made++)
      make(*pattern, _layout[next], next + 1 < _layout.size() ? _layout[next + 1] : _sps.ctbs(), _out, key ? &other : nullptr);
  };
  _out.assign(frame.begin(), frame.begin() + static_cast<ptrdiff_t>(_slices[0].code));
  for (const Slice &s : _slices) {
    if (all)
      break;
    const size_t it = static_cast<size_t>(std::find(_layout.begin() + static_cast<ptrdiff_t>(next), _layout.end(), s.address) - _layout.begin());
    if (it == _layout.size()) // (or the slices are not in their order)
      return hand_on(broken(_mixed ? "the whole pictures' slices lie now so, now otherwise" : _layout.empty() ? "no whole picture came yet" : "its slices lie otherwise than in the whole pictures"));
    missing(it), next = it + 1;
    if (Header h(d + s.at, s.end - s.at); key && h.read(_sps, _pps))
      turn(d + s.at, s.end - s.at, h, other, _out);
    else
      _out.insert(_out.end(), frame.begin() + static_cast<ptrdiff_t>(s.code), frame.begin() + static_cast<ptrdiff_t>(s.end));
  }
  missing(_layout.size());
  if (made) {
    _out.insert(_out.end(), frame.begin() + static_cast<ptrdiff_t>(_slices.back().end), frame.end());
    frame.swap(_out);
  }
  if (made && key)
    return _held = {other.ref, 0}, Done::Mended;
  if (lost) { // in its place one that is the same as the newest there is, under its number
    const Other same{like->ref, _held.back()};
    make(*like, 0, _sps.ctbs(), before, &same);
  }
  return hand_on(made || lost ? Done::Mended : Done::Whole);
}

} // namespace fpv
