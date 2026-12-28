#!/usr/bin/env python3
"""Report for the E7 on-phone sampler (samples.bin, see startSampler in e7/qt/main.cpp).

usage: samples.py samples.bin build/SpaghettiKart/SpaghettiKart.sym [text_link_base]

Each sample: wall us and game-thread CPU us since the previous sample, the
game thread's pc and lr, and up to 8 return addresses found on its stack.
A sample counts as blocked when the thread got under 30% of the interval.
"""
import struct
import subprocess
import sys
from collections import Counter

path, sym = sys.argv[1], sys.argv[2]
link_base = int(sys.argv[3], 0) if len(sys.argv) > 3 else 0x80000
data = open(path, 'rb').read()
magic, lo, size, n = struct.unpack_from('<4I', data, 0)
assert magic == 0x31504d53, 'not a samples file'
recs = [struct.unpack_from('<12I', data, 16 + i * 48) for i in range(n)]
# optional time window in seconds from the first sample: E7_T0 / E7_T1
import os
_t0, _t1 = float(os.environ.get('E7_T0', 0)), float(os.environ.get('E7_T1', 1e9))
if _t0 > 0 or _t1 < 1e9:
    _w, _keep = 0.0, []
    for r in recs:
        _w += r[0] / 1e6
        if _t0 <= _w < _t1:
            _keep.append(r)
    recs, n = _keep, len(_keep)


def link(a):
    return a - lo + link_base if lo <= a < lo + size else None


addrs = set()
for r in recs:
    for a in r[2:]:
        if a and link(a) is not None:
            addrs.add(link(a))
addrs = sorted(addrs)
names = {}
if addrs:
    out = subprocess.run(['arm-none-eabi-addr2line', '-f', '-C', '-e', sym] + ['%x' % a for a in addrs],
                         capture_output=True, text=True).stdout.split('\n')
    for i, a in enumerate(addrs):
        fn = out[2 * i] if 2 * i < len(out) else '?'
        names[a] = fn[:90]


def name(a):
    l = link(a)
    return names.get(l, '?') if l is not None else 'outside exe 0x%08x' % a


wall = sum(r[0] for r in recs)
cpu = sum(min(r[1], r[0]) for r in recs)
blocked = [r for r in recs if r[0] and r[1] < 0.3 * r[0]]
running = [r for r in recs if not (r[0] and r[1] < 0.3 * r[0])]
print('%d samples, %.1f s; game thread CPU %.0f%% of wall; %d blocked samples (%.0f%%)'
      % (n, wall / 1e6, 100.0 * cpu / max(wall, 1), len(blocked), 100.0 * len(blocked) / max(n, 1)))


def first_own(r):
    """the innermost frame in our exe: pc, then lr, then the stack scan"""
    for a in r[2:]:
        if a and link(a) is not None:
            return a
    return 0


def table(title, rs, key, top=25):
    c = Counter(key(r) for r in rs)
    print('\n== %s (%d) ==' % (title, len(rs)))
    for k, v in c.most_common(top):
        print('%5.1f%%  %s' % (100.0 * v / max(len(rs), 1), k))


table('running: pc', running, lambda r: name(r[2]))
table('running: own call chain', running,
      lambda r: ' <- '.join(list(dict.fromkeys(name(a) for a in r[2:] if a and link(a) is not None))[:5]), 30)
table('running: innermost own frame', running, lambda r: name(first_own(r)))
table('blocked: pc', blocked, lambda r: name(r[2]))
table('blocked: lr', blocked, lambda r: name(r[3]))
table('blocked: own call chain', blocked,
      lambda r: ' <- '.join(list(dict.fromkeys(name(a) for a in r[3:] if a and link(a) is not None))[:4]), 30)
