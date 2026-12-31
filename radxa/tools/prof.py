# prof.py BINARY F.prof [STAGE] [--lines N]: where kp_bench --prof found the workers (stage 2 demod, 3 decode, 4 sink; none:
# all): the share of the samples by function, and for the N hottest (10) by source line (the innermost inlined one).
import sys, subprocess, collections, os
args = [a for a in sys.argv[1:] if not a.startswith("--")]
nlines = int(sys.argv[sys.argv.index("--lines") + 1]) if "--lines" in sys.argv else 10
if "--lines" in sys.argv: args.remove(str(nlines))
binary, prof = args[0], args[1]; stage = int(args[2]) if len(args) > 2 else 0
A2L = os.environ.get("ADDR2LINE", "aarch64-none-linux-gnu-addr2line") if b"aarch64" in subprocess.run(["file", binary], capture_output=True).stdout else "addr2line"
pcs = [l.split() for l in open(prof)]
by_stage = collections.Counter(int(p[2]) for p in pcs)
pcs = [p[0] for p in pcs if not stage or int(p[2]) == stage % 6]  # (6: the follower's own thread, whose samples are of stage 0)
uniq = sorted(set(pcs))
out = subprocess.run([A2L, "-f", "-C", "-i", "-a", "-e", binary] + ["0x" + u for u in uniq], capture_output=True, text=True).stdout.split("\n")
# per address: "0x..." then pairs (function, file:line), innermost first
info = {}; cur = None
i = 0
while i < len(out):
    l = out[i]
    if l.startswith("0x"): cur = l[2:].lstrip("0"); info[cur] = []; i += 1
    elif cur is not None and i + 1 < len(out): info[cur].append((l, out[i + 1].split(" (")[0])); i += 2
    else: i += 1
def short(f):
    f = f.replace("kp::", "").replace("(anonymous namespace)::", "")
    return f if len(f) < 110 else f[:107] + "..."
outer = collections.Counter(); inner = collections.Counter(); n = len(pcs)
for p in pcs:
    fr = info.get(p.lstrip("0"), [("?", "?")]) or [("?", "?")]
    outer[short(fr[-1][0])] += 1
    f = fr[0][1]; f = "/".join(f.split("/")[-1:])
    inner[(short(fr[-1][0]), f)] += 1
print("samples", n, "by stage", dict(by_stage))
print("-- by function (outermost, not inlined)")
for f, c in outer.most_common(22): print(f"{100 * c / n:5.1f} %  {f}")
print("-- by line (innermost)")
for (f, l), c in inner.most_common(nlines * 3): print(f"{100 * c / n:5.1f} %  {l:28s} in {f[:80]}")
