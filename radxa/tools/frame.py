# frame.py F.rgbx N OUT.png [HEIGHT]: picture N of a file of kp_bench --out (720 x 576 PAL; HEIGHT 484: NTSC)
# frame.py --psnr A.rgbx B.rgbx [HEIGHT]: PSNR of B's pictures against A's, picture by picture: all, the worst, how many differ
import sys, numpy as np
W = 720
def load(f, h): return np.memmap(f, np.uint8, "r").reshape(-1, h, W, 4)
if sys.argv[1] == "--psnr":
    h = int(sys.argv[4]) if len(sys.argv) > 4 else 576
    a, b = load(sys.argv[2], h), load(sys.argv[3], h)
    n = min(len(a), len(b)); ps = []; differ = 0; worst = 0
    for i in range(n):
        d = a[i, :, :, :3].astype(np.int16) - b[i, :, :, :3]
        m = float((d.astype(np.float64) ** 2).mean()); differ += m > 0; worst = max(worst, int(abs(d).max()))
        ps.append(99.0 if m == 0 else 10 * np.log10(255 ** 2 / m))
    ps = np.array(ps)
    print(f"{len(a)} and {len(b)} pictures; {differ} of {n} differ; PSNR mean {ps.mean():.1f} dB, worst {ps.min():.1f} (picture {ps.argmin()}); largest difference {worst} levels")
else:
    from PIL import Image
    h = int(sys.argv[4]) if len(sys.argv) > 4 else 576
    a = load(sys.argv[1], h)
    Image.fromarray(np.ascontiguousarray(a[int(sys.argv[2]), :, :, :3])).save(sys.argv[3])
    print(len(a), "pictures")
