#!/usr/bin/env python3
"""Report for the on-phone sampler (e7/e7_diag.cpp, sample.on -> samples.bin).
usage: samples.py samples.bin GoldenEye-<version>.sym [text_link_base]
Each sample is the registered thread that ran most in ~3 ms."""
import struct, subprocess, sys
from collections import Counter
d = open(sys.argv[1], 'rb').read()
base = int(sys.argv[3], 0) if len(sys.argv) > 3 else 0x80000
magic, lo, size, n, nt = struct.unpack_from('<5I', d, 0)
assert magic == 0x32504d53, 'not a SMP2 file'
th = [d[20 + i * 16:36 + i * 16].split(b'\0')[0].decode() for i in range(nt)]
R = [struct.unpack_from('<13I', d, 20 + nt * 16 + i * 52) for i in range(n)]
own = lambda a: lo <= a < lo + size
ad = sorted({a - lo + base for r in R for a in r[3:] if own(a)})
out = subprocess.run(['arm-none-eabi-addr2line', '-f', '-C', '-e', sys.argv[2]], input='\n'.join('%x' % a for a in ad),
                     capture_output=True, text=True).stdout.split('\n')
nm = {a: out[2 * i][:80] for i, a in enumerate(ad)}
name = lambda a: nm[a - lo + base] if own(a) else 'outside 0x%05xxxx' % (a >> 12)
wall = sum(r[1] for r in R) or 1
print('%d samples, %.1f s, game threads %.0f%% of the CPU' % (n, wall / 1e6, 100.0 * sum(r[2] for r in R) / wall))
def table(t, rs, key, top=30):
    print('\n== %s (%d) ==' % (t, len(rs)))
    for k, v in Counter(map(key, rs)).most_common(top): print('%5.1f%%  %s' % (100.0 * v / max(1, len(R)), k))
table('thread', R, lambda r: th[r[0] - 1] if r[0] else '(none of ours)')
for i, t in enumerate(th):
    rs = [r for r in R if r[0] == i + 1]
    if len(rs) < n * 0.02: continue
    table(t + ': pc', rs, lambda r: name(r[3]))
    ext = [r for r in rs if not own(r[3])]
    table(t + ': outside the exe, called from (lr, else stack; can be stale)', ext, lambda r: next((name(a) for a in r[4:] if own(a)), '?'), 20)
