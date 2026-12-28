#!/usr/bin/env python3
"""
Hottest functions of the profiled one-player race frames, from the plugin's
per-block counts (build/skprof/hot.csv) and the binary's symbols.

  python3 hot.py build/skprof [top_n] [--callers] [--mode N]
  (--mode: the screen mode the run counted, SKPROF_HOTMODE: 0 1P, 1 2P, 3 3P/4P)

Runs nm from the arm toolchain (inside nokia-skprof) or reads <dir>/syms.txt
(`arm-linux-gnueabi-nm -n -C --defined-only skprof`, written by run.sh).
Cycle estimate: 1.4 cycles per instruction (the race's mix in the
c1/sm64 cost model) + 60 per cache miss.
"""
import bisect, collections, os, sys

args = sys.argv[1:]
mode = "0"
if "--mode" in args:
    k = args.index("--mode")
    mode = args[k + 1]
    del args[k:k + 2]
args = [a for a in args if a != "--callers"]
d = args[0] if args else "/work/build/skprof"
top = int(args[1]) if len(args) > 1 else 45

addrs, names = [], []
for line in open(os.path.join(d, "syms.txt"), errors="replace"):
    parts = line.rstrip("\n").split(" ", 2)
    if len(parts) < 3 or parts[1] not in "tTwW":
        continue
    addrs.append(int(parts[0], 16))
    names.append(parts[2])

fn = collections.defaultdict(lambda: [0, 0, 0])   # insns, imiss, dmiss
for line in open(os.path.join(d, "hot.csv")):
    va, n, ex, im, dm = line.split(",")
    va = int(va, 16)
    i = bisect.bisect_right(addrs, va) - 1
    name = names[i] if i >= 0 else "?"
    f = fn[name]
    f[0] += int(n) * int(ex)
    f[1] += int(im)
    f[2] += int(dm)

frames = None
try:
    import csv
    rows = list(csv.DictReader(open(os.path.join(d, "frames.csv"))))
    frames = sum(1 for r in rows if r["gamestate"] == "4" and r.get("screen_mode", "0") == mode)
except Exception:
    pass

cyc = {k: v[0] * 1.4 + (v[1] + v[2]) * 60 for k, v in fn.items()}
total = sum(cyc.values())
print(f"race frames (screen mode {mode}): {frames}; est. {total / 680e3 / max(1, frames or 1):.1f} ms/frame CPU at 680 MHz\n")
print(f"{'%':>5} {'ms/fr':>6} {'Minsn/fr':>8} {'miss%':>5}  function")
acc = 0
for name, c in sorted(cyc.items(), key=lambda kv: -kv[1])[:top]:
    v = fn[name]
    acc += c
    per = max(1, frames or 1)
    print(f"{100 * c / total:5.1f} {c / 680e3 / per:6.2f} {v[0] / 1e6 / per:8.3f} {100 * (v[1] + v[2]) * 60 / c:5.0f}  {name[:110]}")
print(f"\ntop {top}: {100 * acc / total:.1f}% of the race CPU")


# --callers: who calls memcpy / memset (needs memcpy.csv, written by prof_host)
if "--callers" in sys.argv:
    path = os.path.join(d, "home", "memcpy.csv")
    sites = collections.defaultdict(lambda: [0, 0])
    for line in open(path):
        ra, kind, calls, nbytes = line.strip().split(",")
        i = bisect.bisect_right(addrs, int(ra, 16)) - 1
        f = sites[(names[i] if i >= 0 else "?", kind)]
        f[0] += int(calls)
        f[1] += int(nbytes)
    per = max(1, frames or 1)
    print(f"\n{'calls/fr':>9} {'KB/fr':>8} {'B/call':>7}  kind    caller")
    for (name, kind), (calls, nbytes) in sorted(sites.items(), key=lambda kv: -kv[1][1])[:25]:
        print(f"{calls / per:9.1f} {nbytes / per / 1024:8.1f} {nbytes // max(1, calls):7d}  {kind:7} {name[:100]}")
