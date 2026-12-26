#!/usr/bin/env python3
"""callers.py <program> <calls file> <frames> [n]: who calls the software float
routines, by function and by source line, busiest n of each.  The calls file
is what the harness writes with CALLS=file."""
import sys, subprocess, collections, bisect
prog, f, frames = sys.argv[1], sys.argv[2], int(sys.argv[3])
top = int(sys.argv[4]) if len(sys.argv) > 4 else 25
rows = [l.split() for l in open(f)]
loc = subprocess.run(['m68k-linux-gnu-addr2line', '-e', prog], input='\n'.join(r[0] for r in rows) + '\n',
                     capture_output=True, text=True).stdout.split('\n')
sy = sorted((int(p[0], 16), p[2]) for p in (l.split() for l in subprocess.run(['m68k-linux-gnu-nm', prog],
            capture_output=True, text=True).stdout.split('\n')) if len(p) == 3 and p[1] in 'tTwW')
ks = [a for a, _ in sy]
by_fn, by_line = collections.defaultdict(collections.Counter), collections.defaultdict(collections.Counter)
for r, l in zip(rows, loc):
    op = r[1].strip('_').replace('sf3', '').replace('sf2', '<>')
    by_fn[sy[bisect.bisect_right(ks, int(r[0], 16)) - 1][1]][op] += int(r[2])
    by_line[l.split('/')[-1].split(' (')[0]][op] += int(r[2])
print('float calls a frame: %d' % (sum(sum(c.values()) for c in by_fn.values()) / frames))
for t in (by_fn, by_line):
    for k, c in sorted(t.items(), key=lambda kv: -sum(kv[1].values()))[:top]:
        print('%8d  %-32s %s' % (sum(c.values()) / frames, k, ' '.join('%s %d' % (o, v / frames) for o, v in c.most_common(7))))
    print()
