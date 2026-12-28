// fpvNOW: eight floats at a time, for the few passes that take the most time, where the processor has AVX2 and FMA (the build
// for x86-64-v3). The four-float passes stay as they are for all others. Some sums are added up in another order: the last bit can differ.
#pragma once
#include "vec.h"

#if defined(__AVX2__) && defined(__FMA__)
#define KP_EIGHTS 1
#include <cstdint>

namespace kp {

typedef float v8f __attribute__((vector_size(32)));
typedef uint32_t v8u __attribute__((vector_size(32)));
typedef int32_t v8i __attribute__((vector_size(32)));

inline v8f load8(const float *p) {
  v8f v;
  __builtin_memcpy(&v, p, sizeof v);
  return v;
}
inline void store8(float *p, v8f v) { __builtin_memcpy(p, &v, sizeof v); }
inline v8f join(v4f a, v4f b) { return __builtin_shufflevector(a, b, 0, 1, 2, 3, 4, 5, 6, 7); }
inline v4f low4(v8f v) { return __builtin_shufflevector(v, v, 0, 1, 2, 3); }
inline v4f high4(v8f v) { return __builtin_shufflevector(v, v, 4, 5, 6, 7); }
inline v8f all8(float x) { return v8f{x, x, x, x, x, x, x, x}; }

}  // namespace kp
#endif
