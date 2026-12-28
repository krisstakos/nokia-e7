#!/usr/bin/env python3
"""
Hottest functions of a c2c profile run (e7/prof/run.sh), from the plugin's
per-block counts (hot.csv) and the binary's symbols (syms.txt).

  python3 sources/c2c/e7/prof/hot.py build/c2cprof [top_n]

Cycle estimate: 1.4 cycles per instruction + 60 per L1 miss (the c1/sm64
cost model). Recompiled game functions show up as ZZ_<address>; group "zz"
sums all of them, "pcsx" the emulator core, "unai"/"gpulib" the GPU,
"spu" dfsound.
"""
import bisect, collections, os, sys

d = sys.argv[1] if len(sys.argv) > 1 else "/work/build/c2cprof"
top = int(sys.argv[2]) if len(sys.argv) > 2 else 40

addrs, names = [], []
for line in open(os.path.join(d, "syms.txt"), errors="replace"):
    parts = line.rstrip("\n").split(" ", 2)
    if len(parts) < 3 or parts[1] not in "tTwW":
        continue
    addrs.append(int(parts[0], 16))
    names.append(parts[2])

frames = 0
for line in open(os.path.join(d, "insn.csv")):
    if line.startswith("0,"):
        frames += 1
frames = max(1, frames - 1)

fn = collections.defaultdict(lambda: [0, 0, 0])   # insns, imiss, dmiss
for line in open(os.path.join(d, "hot.csv")):
    va, n, ex, im, dm = line.split(",")
    i = bisect.bisect_right(addrs, int(va, 16)) - 1
    f = fn[names[i] if i >= 0 else "?"]
    f[0] += int(n) * int(ex)
    f[1] += int(im)
    f[2] += int(dm)


def group(name):
    if name.startswith("ZZ_"):
        return "zz (recompiled game)"
    for pre, g in (("gte", "pcsx gte"), ("psx", "pcsx core"), ("EMU_", "emu helpers"),
                   ("cdr", "pcsx cdrom"), ("ISO", "pcsx cdrom"), ("sprite_driver", "unai"),
                   ("gpu", "unai/gpulib"), ("Gpu", "unai/gpulib"), ("do_cmd", "unai/gpulib"),
                   ("mix_", "spu"), ("SPU", "spu"), ("do_samples", "spu"), ("mem", "libc mem*"),
                   ("conv", "frame conversion")):
        if name.startswith(pre):
            return g
    return "other"


cyc = {k: v[0] * 1.4 + (v[1] + v[2]) * 60 for k, v in fn.items()}
total = sum(cyc.values()) or 1
print(f"{frames} frames; est. {total / 680e3 / frames:.1f} ms/frame CPU at 680 MHz\n")
groups = collections.Counter()
for k, c in cyc.items():
    groups[group(k)] += c
for g, c in groups.most_common():
    print(f"{100 * c / total:5.1f}% {c / 680e3 / frames:6.2f} ms/fr  {g}")
print(f"\n{'%':>5} {'ms/fr':>6} {'Minsn/fr':>8} {'miss%':>5}  function")
acc = 0
for name, c in sorted(cyc.items(), key=lambda kv: -kv[1])[:top]:
    v = fn[name]
    acc += c
    print(f"{100 * c / total:5.1f} {c / 680e3 / frames:6.2f} {v[0] / 1e6 / frames:8.3f} "
          f"{100 * (v[1] + v[2]) * 60 / max(c, 1):5.0f}  {name[:100]}")
print(f"\ntop {top}: {100 * acc / total:.1f}% of the CPU")
