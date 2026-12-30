"""score.py <shots dir> <reference tag> <tag>...: see exact.sh.  3D view only.
An odd pixel is unlike every pixel within two of it in the reference."""
import os, sys, numpy as np
from PIL import Image
S, REF, VIEW = sys.argv[1], sys.argv[2], 192
rd = lambda *p: np.array(Image.open(os.path.join(S, *p))).astype(int)[:VIEW]
def odd(a, b, t=32):
    h = np.abs(a - b).max(2) > t
    for y in range(-2, 3):
        for x in range(-2, 3):
            h &= np.abs(b - np.roll(a, (y, x), (0, 1))).max(2) > t
    return h.sum()
for d in ('demo1', 'demo2', 'demo3'):
    files = sorted(f for f in os.listdir(os.path.join(S, REF, d)) if f.endswith('.ppm'))
    for t in sys.argv[3:]:
        c, n, o = np.zeros(4), 0, 0
        for f in files:
            a, b = rd(REF, d, f), rd(t, d, f)
            m = np.abs(a - b).max(2); n += m.size; o += odd(a, b)
            c += [(m > k).sum() for k in (2, 8, 16, 32)]
        print('%s %-10s %d images: off by >2 %.2f%%  >8 %.2f%%  >16 %.3f%%  >32 %.4f%%  odd pixels %d'
              % ((d, t, len(files)) + tuple(100 * c / n) + (o,)))
