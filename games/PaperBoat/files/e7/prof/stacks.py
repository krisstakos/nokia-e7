#!/usr/bin/env python3
"""
Call stacks sampled by prof_host.cpp (PBPROF_LOCKS=1: every mutex lock;
PBPROF_COPYSTACKS=1: one per ~4 KB hashed by std::_Hash_bytes), from <run>/home/locks.csv,
counted in world/battle frames only. Prints the most frequent stacks, innermost first.

  python3 stacks.py build/pbprof/run-stacks [depth]
"""
import bisect, collections, os, sys

d = sys.argv[1] if len(sys.argv) > 1 else "/work/build/pbprof/run-stacks"
depth = int(sys.argv[2]) if len(sys.argv) > 2 else 6
addrs, names = [], []
for line in open(os.path.join(d, "syms.txt"), errors="replace"):
    p = line.rstrip("\n").split(" ", 2)
    if len(p) == 3 and p[1] in "tTwW":
        addrs.append(int(p[0], 16))
        names.append(p[2])


def sym(pc):
    i = bisect.bisect_right(addrs, pc & ~1) - 1
    n = names[i] if i >= 0 else hex(pc)
    return n.split("(")[0][:70]


stacks = collections.Counter()
total = 0
for line in open(os.path.join(d, "home", "locks.csv")):
    f = line.strip().split(",")
    n = int(f[0])
    pcs = [int(x, 16) for x in f[1:] if x and int(x, 16)]
    total += n
    stacks[tuple(sym(pc) for pc in pcs[:depth])] += n
print(f"{total} samples\n")
for st, n in stacks.most_common(25):
    print(f"{100 * n / total:5.1f}%  " + "  <  ".join(st))
