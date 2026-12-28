#!/usr/bin/env python3
"""Hottest functions of a SM64PROF_HOT=1 run: hot.py build/sm64prof [top]
Cycles as in sources/SpaghettiKart/e7/prof/hot.py: 1.4 per instruction + 60 per cache miss."""
import bisect, collections, os, sys
d = sys.argv[1]
top = int(sys.argv[2]) if len(sys.argv) > 2 else 40
addrs, names = [], []
for line in open(os.path.join(d, "syms.txt"), errors="replace"):
    p = line.rstrip("\n").split(" ", 2)
    if len(p) == 3 and p[1] in "tTwW":
        addrs.append(int(p[0], 16)); names.append(p[2])
fn = collections.defaultdict(lambda: [0, 0])
for line in open(os.path.join(d, "hot.csv")):
    va, n, ex, im, dm = line.split(",")
    i = bisect.bisect_right(addrs, int(va, 16)) - 1
    f = fn[names[i] if i >= 0 else "?"]
    f[0] += int(n) * int(ex); f[1] += int(im) + int(dm)
frames = max(1, sum(1 for _ in open(os.path.join(d, "frames.csv"))) - 1)
cy = {k: v[0] * 1.4 + v[1] * 60 for k, v in fn.items()}
tot = sum(cy.values())
print("%d frames, est. %.2f ms/frame at 680 MHz" % (frames, tot / 680e3 / frames))
for k, c in sorted(cy.items(), key=lambda x: -x[1])[:top]:
    print("%5.1f%% %6.2f ms %7.3f Minsn  miss %3.0f%%  %s" % (100 * c / tot, c / 680e3 / frames, fn[k][0] / 1e6 / frames, 6000 * fn[k][1] / c, k[:80]))
