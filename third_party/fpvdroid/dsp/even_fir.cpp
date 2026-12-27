// fpvDROID front end: a filter of 23 taps that are the same from either end. See even_fir.h.
#include "even_fir.h"

#include "vec8.h"

namespace kp {

#if defined(KP_EIGHTS)
// Eight outputs to a vector, two vectors side by side.
static void eights(const float *taps, const float *s, int n, float *out) {
  constexpr int kMiddle = kFirHistory / 2, kPass = 16;
  static_assert(kPass <= EvenFir<Lanes32>::kOver);
  for (int j = 0; j < n; j += kPass) {
    const float *const first = s + j - kFirHistory, *const last = s + j;
    const v8f middle = all8(taps[kMiddle]);
    v8f a = middle * load8(first + kMiddle), b = middle * load8(first + kMiddle + 8);
    each_of<kMiddle>([&](auto tap) KP_LANE_FN {
      constexpr int t = decltype(tap)::value;
      const v8f h = all8(taps[t]);
      a += h * (load8(first + t) + load8(last - t));
      b += h * (load8(first + t + 8) + load8(last - t + 8));
    });
    store8(out + j, a), store8(out + j + 8, b);
  }
}
#endif

// The middle tap's product, then each pair of taps' (the samples either side added first). kVectors of outputs side by
// side: most of what one's windows are of another's are too, and is loaded once.
template <class N> void EvenFir<N>::run(const T *s, int n, T *out) const {
#if defined(KP_EIGHTS)
  if constexpr (N::kN == 4) return eights(_h, s, n, out);
#endif
  using V = typename N::V;
  constexpr int kN = N::kN, kMiddle = kFirHistory / 2;
  constexpr int kFirst = kFront - kFirHistory, kLast = kFront;  // an output's window, in what is read from s - kFront on
  const T *const taps = _h;
  N::run([=]() KP_LANE_FN {
    V h[kMiddle / kN + 1];
    for (int i = 0; i <= kMiddle / kN; i++) h[i] = N::load(taps + kN * i);
    for (int j = 0; j < n; j += kVectors * kN) {
      const typename N::template Windows<kFront / kN + kVectors> w(s + j - kFront);
      V a[kVectors];
      for (int v = 0; v < kVectors; v++)
        a[v] = N::template splat<kMiddle % kN>(h[kMiddle / kN]) * w.template from<kFirst + kMiddle>(v);
      each_of<kMiddle>([&](auto tap) KP_LANE_FN {
        constexpr int t = decltype(tap)::value;
        for (int v = 0; v < kVectors; v++)
          a[v] += N::template splat<t % kN>(h[t / kN]) * (w.template from<kFirst + t>(v) + w.template from<kLast - t>(v));
      });
      for (int v = 0; v < kVectors; v++) N::store(out + j + kN * v, a[v]);
    }
  });
}

template class EvenFir<Lanes32>;
#if defined(__aarch64__)
template class EvenFir<Lanes16>;
#endif

}  // namespace kp
