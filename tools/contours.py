#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# The lines behind the menu (src/contour_art.h): a made-up hill's contours, its top the logo's prop, tight round it and wider away
# from it. In the menu's dp from the rail's left edge and the window's top. tools/contours.py > src/contour_art.h
import contourpy
import numpy as np

PROP, LEFT, RIGHT, LOW = (37, 35), -420, 1420, 1000
gx, gy = np.meshgrid(np.arange(LEFT, RIGHT + 4, 4), np.arange(-20, LOW + 4, 4))
r = np.hypot(gx - PROP[0], gy - PROP[1])
z = -np.log1p(r / 42) * 3.1
dice = np.random.default_rng(7)
for _ in range(70):  # hollows and rises, none near the prop
    x, y, s = dice.uniform(LEFT, RIGHT), dice.uniform(-40, LOW + 40), dice.uniform(56, 133)
    z += dice.uniform(-.62, .62) * np.exp(-((gx - x) ** 2 + (gy - y) ** 2) / 2 / s / s) * np.clip(r / 224, 0, 1)
levels = np.arange(z.min(), z.max(), .235)
orange = int(np.argmin(abs(levels + 3.1 * np.log1p(2.55))))


def fewer(p, near=.22):  # (Douglas-Peucker)
    if len(p) < 3:
        return p
    a, b = p[0], p[-1]
    d = b - a
    n = np.hypot(*d)
    off = np.hypot(*(p - a).T) if n < 1e-6 else abs(d[0] * (p[:, 1] - a[1]) - d[1] * (p[:, 0] - a[0])) / n
    k = int(np.argmax(off))
    return np.array([a, b]) if off[k] <= near else np.vstack([fewer(p[:k + 1], near)[:-1], fewer(p[k:], near)])


out = []
for i, level in enumerate(levels):
    kind = 2 if i == orange else 1 if i % 5 == 0 else 0
    for line in contourpy.contour_generator(gx, gy, z).lines(level):
        q = np.rint(fewer(line) * 4).astype(int)
        if len(q) > 2:
            out.append([kind, len(q), *q.ravel()])
print("// SPDX-License-Identifier: GPL-2.0-only\n// Made by tools/contours.py: the lines behind the menu. Each: its kind (0 a line, 1 every fifth, 2 the orange one), how many points,\n"
      "// then those, x and y in quarters of a dp from the rail's left edge and the window's top.\n#pragma once\n#include <cstdint>\n\nnamespace fpv {\n\ninline constexpr int16_t kContours[] = {")
text = ",".join(str(v) for line in out for v in line)
while text:
    cut = len(text) if len(text) <= 150 else text.rfind(",", 0, 150) + 1
    print("    " + text[:cut])
    text = text[cut:]
print("};\n\n} // namespace fpv")
