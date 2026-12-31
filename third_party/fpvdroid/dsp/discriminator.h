// fpvDROID front end: the FM discriminator, and the angle of a product of two samples it is made of, which also says
// where a weak signal's carrier is (carrier_lines.cpp). Written once, for either arithmetic (lanes.h).
#pragma once
#include <cstdint>
#include <cstring>

#include "lanes.h"
#include "vec8.h"

namespace kp {

// The angle of (x, y), rad, without a branch (a polynomial, off by 1e-4 rad at the most), in two steps: the smaller of
// |x| and |y| over the larger, and from that the angle, put where (x, y) is.
template <class N> struct Angle {
  using V = typename N::V;
  // (what the larger is taken to be at the least: in 16-bit floats the smallest that has all its bits)
  V p3 = N::all(-0.0464964749f), p2 = N::all(0.15931422f), p1 = N::all(-0.327622764f), half_pi = N::all(1.57079637f),
    pi = N::all(3.14159274f), least = N::all(N::kHalf ? 1.f / 16384 : 1e-20f);

  KP_LANE_FN V ratio(V y, V x) const {
    const V ax = size(x), ay = size(y);
    return vmin(ax, ay) * N::over(vmax(vmax(ax, ay), least));
  }
  KP_LANE_FN V angle(V ratio, V y, V x) const {
    const V s = ratio * ratio;
    V a = ratio + ratio * (((p3 * s + p2) * s + p1) * s);
    a = N::where_over(size(y), size(x), half_pi - a, a);
    a = N::where_over(V{}, x, pi - a, a);
    return signed_as(a, y);
  }

  // |v|, and v (0 or more) with the sign of `of`: by their sign bits
  typedef typename N::Whole W __attribute__((vector_size(16)));
  static constexpr typename N::Whole kSign = static_cast<typename N::Whole>(typename N::Whole{1} << (8 * sizeof(typename N::Whole) - 1));
  KP_LANE_FN static V size(V v) { return reinterpret_cast<V>(reinterpret_cast<W>(v) & ~(W{} + kSign)); }
  KP_LANE_FN static V signed_as(V v, V of) {
    return reinterpret_cast<V>(reinterpret_cast<W>(v) | (reinterpret_cast<W>(of) & (W{} + kSign)));
  }
};

// The discriminator: out[i] = the angle from sample i - 1 to sample i of (r, q), times k, and onto(i) (for i to i + 3,
// four floats), for i < n. r and q are read from N::kN entries before the first on, and up to kDiscriminatorOver past n.
// Four vectors of outputs side by side: an output's steps hang on one another in a row some 60 cycles long on a phone's
// core, and it looks no more than a hundred or so instructions ahead for others to do meanwhile. MEASURED (LG G7,
// 16-bit floats, eight outputs): 92 cycles with one, 61 with two, 40 with four, on a Cortex-A75; 92, 58 and 48 on an A55.
constexpr int kDiscriminatorOver = 32;
#if defined(KP_EIGHTS)
// Angle (above) and discriminate (below) with eight to a vector, two of those side by side
struct Angle8 {
  v8f p3 = all8(-0.0464964749f), p2 = all8(0.15931422f), p1 = all8(-0.327622764f), half_pi = all8(1.57079637f),
    pi = all8(3.14159274f), least = all8(1e-20f);
  KP_LANE_FN static v8f size(v8f v) { return reinterpret_cast<v8f>(reinterpret_cast<v8u>(v) & (v8u{} + 0x7fffffffu)); }
  KP_LANE_FN static v8f signed_as(v8f v, v8f of) {
    return reinterpret_cast<v8f>(reinterpret_cast<v8u>(v) | (reinterpret_cast<v8u>(of) & (v8u{} + 0x80000000u)));
  }
  KP_LANE_FN v8f ratio(v8f y, v8f x) const {
    const v8f ax = size(x), ay = size(y);
    return vmin(ax, ay) * (all8(1.f) / vmax(vmax(ax, ay), least));
  }
  KP_LANE_FN v8f angle(v8f ratio, v8f y, v8f x) const {
    const v8f s = ratio * ratio;
    v8f a = ratio + ratio * (((p3 * s + p2) * s + p1) * s);
    a = size(y) > size(x) ? half_pi - a : a;
    a = x < 0 ? pi - a : a;
    return signed_as(a, y);
  }
};
template <class Onto>
void discriminate8(const float *r, const float *q, int n, float k, Onto onto, float *out) {
  constexpr int kPass = 16;
  const Angle8 of;
  const auto pass = [=](int i, float *to) KP_LANE_FN {
    v8f re[2], im[2], a[2];
    for (int v = 0; v < 2; v++) {
      const float *const pr = r + i + 8 * v, *const pq = q + i + 8 * v;
      const v8f r1 = load8(pr), q1 = load8(pq), rb = load8(pr - 1), qb = load8(pq - 1);
      re[v] = r1 * rb + q1 * qb, im[v] = q1 * rb - r1 * qb;
    }
    for (int v = 0; v < 2; v++) a[v] = of.ratio(im[v], re[v]);
    for (int v = 0; v < 2; v++) a[v] = of.angle(a[v], im[v], re[v]);
    for (int v = 0; v < 2; v++) store8(to + 8 * v, a[v] * all8(k) + join(onto(i + 8 * v), onto(i + 8 * v + 4)));
  };
  int i = 0;
  for (; i + kPass <= n; i += kPass) pass(i, out + i);
  if (i == n) return;
  float last[kPass];
  pass(i, last);
  std::memcpy(out + i, last, static_cast<size_t>(n - i) * sizeof(float));
}
#endif

template <class N, class Onto>
void discriminate(const typename N::T *r, const typename N::T *q, int n, float k, Onto onto, float *out) {
#if defined(KP_EIGHTS)
  if constexpr (N::kN == 4) return discriminate8(r, q, n, k, onto, out);
#endif
  using V = typename N::V;
  constexpr int kN = N::kN, kSide = 4, kPass = kSide * kN;
  static_assert(kPass <= kDiscriminatorOver);
  N::run([=]() KP_LANE_FN {
    const Angle<N> of;
    const auto pass = [=](int i, float *to) KP_LANE_FN {
      V re[kSide], im[kSide], a[kSide], r0 = N::load(r + i - kN), q0 = N::load(q + i - kN);
      for (int v = 0; v < kSide; v++) {
        const V r1 = N::load(r + i + kN * v), q1 = N::load(q + i + kN * v);
        const V rb = N::before(r0, r1), qb = N::before(q0, q1);
        re[v] = r1 * rb + q1 * qb, im[v] = q1 * rb - r1 * qb;
        r0 = r1, q0 = q1;
      }
      for (int v = 0; v < kSide; v++) a[v] = of.ratio(im[v], re[v]);
      for (int v = 0; v < kSide; v++) a[v] = of.angle(a[v], im[v], re[v]);
      for (int v = 0; v < kSide; v++)
        N::wide(a[v], [&](int at, v4f four) KP_LANE_FN {
          store4(to + kN * v + at, four * all4(k) + onto(i + kN * v + at));
        });
    };
    int i = 0;
    for (; i + kPass <= n; i += kPass) pass(i, out + i);
    if (i == n) return;
    float last[kPass];
    pass(i, last);
    std::memcpy(out + i, last, static_cast<size_t>(n - i) * sizeof(float));
  });
}

}  // namespace kp
