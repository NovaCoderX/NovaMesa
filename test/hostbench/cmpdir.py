#!/usr/bin/env python3
"""cmpdir.py <dir a> <dir b> [prefix]: compare two sets of PPM images.

For each group of images (the name up to the first digit): pixels that differ
at all, by more than 8 and by more than 32 levels in a channel, and "holes":
pixels that differ by more than 32 from the other image and from everything
around the same place in it, which is what a gap between triangles looks like
and a neighbouring texel does not."""
import sys, os, re, collections
import numpy as np
def rd(p):
    b = open(p, 'rb').read(); h = re.match(rb'P6\s+(\d+)\s+(\d+)\s+255\s', b); w, g = int(h.group(1)), int(h.group(2))
    return np.frombuffer(b[h.end():], np.uint8).reshape(g, w, 3).astype(np.int16)
A, B = sys.argv[1:3]; pre = sys.argv[3] if len(sys.argv) > 3 else ''
g = collections.OrderedDict()
for f in sorted(os.listdir(A)):
    if not f.endswith('.ppm') or not f.startswith(pre) or not os.path.exists(os.path.join(B, f)): continue
    a, b = rd(os.path.join(A, f)), rd(os.path.join(B, f)); d = np.abs(a - b).max(2)
    hole = d > 32
    for y in range(-2, 3):
        for x in range(-2, 3):
            hole &= np.abs(b - np.roll(a, (y, x), (0, 1))).max(2) > 32
    v = g.setdefault(re.sub(r'\d.*', '', f), np.zeros(6)); v += [1, d.size, (d > 0).sum(), (d > 8).sum(), (d > 32).sum(), hole.sum()]
for k, v in g.items():
    print('%-14s %4d images: differ %7.3f%%  by > 8 %7.3f%%  by > 32 %7.3f%%  holes %d' % (k, v[0], 100*v[2]/v[1], 100*v[3]/v[1], 100*v[4]/v[1], v[5]))
