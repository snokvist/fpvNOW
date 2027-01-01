#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""prof.py PROGRAM PROF.txt SECONDS [NM]: prof's addresses by function. PROGRAM: the one that is not stripped."""
import bisect, collections, subprocess, sys
prog, prof, sec = sys.argv[1], sys.argv[2], float(sys.argv[3])
nm = sys.argv[4] if len(sys.argv) > 4 else "nm"
head = subprocess.run([nm.replace("nm", "readelf") if nm.endswith("nm") else "readelf", "-lW", prog], capture_output=True, text=True).stdout
shift = 0
for l in head.splitlines():  # (file offset to address, of the part that is code)
    f = l.split()
    if f[:1] == ["LOAD"] and "E" in "".join(f[6:-1]):
        shift = int(f[2], 16) - int(f[1], 16)
syms = []
for l in subprocess.run([nm, "-C", "-n", prog], capture_output=True, text=True).stdout.splitlines():
    f = l.split(" ", 2)
    if len(f) == 3 and f[0] and f[1] in "tTwWiu" and not f[2].startswith("$"):
        syms.append((int(f[0], 16), f[2]))
at = [s[0] for s in syms]
by = collections.defaultdict(collections.Counter)
for l in open(prof):
    f = l.split()
    if len(f) < 4:
        continue
    t, n, kind, a = f[0], int(f[1]), f[2], f[3]
    name = "[kernel]" if kind == "k" else "[" + f[4].split("/")[-1] + "]" + (" from " + syms[max(0, bisect.bisect(at, int(f[5], 16) + shift) - 1)][1][:90] if len(f) > 5 else "") if kind == "l" else syms[max(0, bisect.bisect(at, int(a, 16) + shift) - 1)][1]
    by[t][name] += n
for t, c in sorted(by.items(), key=lambda x: -sum(x[1].values())):
    all_ = sum(c.values())
    if all_ < 0.02 * 999 * sec:
        continue
    print(f"== {t}: {100 * all_ / 999 / sec:.0f} % of a core while sampled")
    for name, n in c.most_common(16):
        if n > 0.01 * 999 * sec:
            print(f"   {100 * n / 999 / sec:5.1f}  {name[:150]}")
