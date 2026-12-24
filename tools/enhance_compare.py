#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
# enhance_compare.py REF.rgb A.fld [B.fld ...]: how near the made-up lines (between a field's own) are to the pictures
# enhance_fields sent (--frames REF.rgb): PSNR of brightness, dB, all fields but the first four, clear of the edges
import sys

import numpy as np

LUMA = np.float32([0.299, 0.587, 0.114])
ref = np.fromfile(sys.argv[1], np.uint8).reshape(-1, 576, 720, 3)
for path in sys.argv[2:]:
    data, at, off, count = open(path, "rb").read(), 0, [], 0
    while at < len(data):
        w, h, upper, n = np.frombuffer(data, "<i4", 4, at)
        at += 16 + 4 * h
        px = np.frombuffer(data, np.uint8, w * h * 4, at).reshape(h, w, 4)[..., :3]
        at += w * h * 4
        count += 1
        if count > 4:
            made = slice(24 + (1 if upper else 0), 552, 2)
            off.append((((px[made, 40:-40] - ref[n % len(ref)][made, 40:-40].astype(np.float32)) @ LUMA) ** 2).mean())
    print(f"{path}: {10 * np.log10(255**2 / np.mean(off)):.2f} dB, {len(off)} fields")
