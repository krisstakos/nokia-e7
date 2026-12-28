#!/usr/bin/env python3
"""
Who takes mutexes in the profiled races (a SKPROF_LOCKS=1 run: home/locks.csv).

  python3 locks.py build/skprof/run-l4 [--mode 3] [top_n]

Each lock is attributed to the first frame of its call stack outside the
shared_ptr / libstdc++ / pthread plumbing.
"""
import bisect, collections, csv, os, re, sys

args = sys.argv[1:]
mode = "0"
if "--mode" in args:
    k = args.index("--mode")
    mode = args[k + 1]
    del args[k:k + 2]
d = args[0]
top = int(args[1]) if len(args) > 1 else 30

addrs, names = [], []
for line in open(os.path.join(d, "syms.txt"), errors="replace"):
    p = line.rstrip("\n").split(" ", 2)
    if len(p) < 3 or p[1] not in "tTwW":
        continue
    addrs.append(int(p[0], 16))
    names.append(p[2])


def sym(pc):
    pc &= ~1
    i = bisect.bisect_right(addrs, pc - 2) - 1   # the return address may be the next function
    return names[i] if i >= 0 else "?"


PLUMB = re.compile(r"^(std::|__gnu_cxx|__gthread|pthread|__pthread|_Sp_|__shared|__weak|_Unwind|__wrap|"
                   r"operator|Ship::ResourceManager::LoadResource\b)")

frames = sum(1 for r in csv.DictReader(open(os.path.join(d, "frames.csv")))
             if r["gamestate"] == "4" and r["screen_mode"] == mode) or 1

by_owner = collections.Counter()
by_stack = collections.Counter()
total = 0
for line in open(os.path.join(d, "home", "locks.csv")):
    f = line.strip().split(",")
    n = int(f[0])
    chain = [sym(int(x, 16)) for x in f[1:] if int(x, 16)]
    total += n
    owner = next((c for c in chain if not PLUMB.match(c)), chain[-1] if chain else "?")
    by_owner[owner] += n
    by_stack[" <- ".join(c[:60] for c in chain[:4])] += n

print(f"race frames (mode {mode}): {frames};  {total / frames:.0f} mutex locks per frame\n")
print(f"{'locks/fr':>9}  first caller outside the shared_ptr/libstdc++ plumbing")
for o, n in by_owner.most_common(top):
    print(f"{n / frames:9.0f}  {o[:120]}")
print(f"\n{'locks/fr':>9}  top call stacks")
for s, n in by_stack.most_common(15):
    print(f"{n / frames:9.0f}  {s}")
