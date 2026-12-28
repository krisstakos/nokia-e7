#!/usr/bin/env python3
"""
E7 frame-time estimate for c2c from the qemu plugin counters (e7/prof/run.sh).

  python3 sources/c2c/e7/prof/analyze.py build/c2cprof [first_frame]

insn.csv holds cumulative counters at each marker: 0 = vblank (frame end),
1/2 = GPU begin/end (DMA chains, GP0 writes, the flip + RGBA5551 conversion),
3/4 = SPU begin/end (dfsound mixing). Per emulated frame:
  core = everything else: the recompiled game code, PCSX core (GTE, CD-ROM,
         timers, DMA, HLE BIOS), memory access helpers
  gpu  = gpu_unai rasterisation + gpulib command parsing + frame conversion
  spu  = dfsound
GL upload/draw on the GUI thread is not included. The cost model is the one
from sources/c1/prof/analyze.py (penalties are estimates, not measurements);
the E7's ARM11 runs at 680 MHz and PAL needs a frame every 20 ms.
"""
import csv, os, statistics, sys

MHZ = 680
BUDGET = 20.0
COST = {
    "alu": (1.0, 1.0), "mul": (2.0, 3.0), "load": (1.0, 2.0), "store": (1.0, 1.0),
    "ldm": (1.0, 1.0), "stm": (1.0, 1.0), "ldstm_regs": (0.5, 0.5),
    "branch": (1.3, 2.5), "varith": (1.5, 4.0), "vdiv": (15.0, 19.0),
    "vldst": (1.0, 2.0), "vmov": (2.0, 4.0), "imiss": (40.0, 80.0), "dmiss": (40.0, 80.0),
}


def load(path):
    rows = []
    with open(path) as f:
        r = csv.reader(f)
        hdr = next(r)
        for row in r:
            rows.append((int(row[0]), [int(x) for x in row[1:]]))
    return hdr[1:], rows


def main(d, first):
    names, rows = load(os.path.join(d, "insn.csv"))
    idx = {n: i for i, n in enumerate(names)}

    def cyc(v, which):
        return sum(v[idx[k]] * c[which] for k, c in COST.items() if k in idx)

    frames = []                       # (core, gpu, spu) counter vectors per frame
    prev0 = None
    acc = {"gpu": [0] * len(names), "spu": [0] * len(names)}
    open_at = {}
    for mid, v in rows:
        if mid == 0:
            if prev0 is not None:
                tot = [b - a for a, b in zip(prev0, v)]
                core = [t - g - s for t, g, s in zip(tot, acc["gpu"], acc["spu"])]
                frames.append((core, acc["gpu"], acc["spu"]))
            prev0 = v
            acc = {"gpu": [0] * len(names), "spu": [0] * len(names)}
            open_at = {}
        elif mid in (1, 3):
            open_at[mid] = v
        elif mid in (2, 4) and (mid - 1) in open_at:
            k = "gpu" if mid == 2 else "spu"
            a = open_at.pop(mid - 1)
            acc[k] = [x + (b - c) for x, b, c in zip(acc[k], v, a)]
    frames = frames[first:]
    if not frames:
        print("no frames")
        return
    ms = lambda c: c / (MHZ * 1000.0)
    print(f"{len(frames)} frames (from #{first}), ARM11 {MHZ} MHz, budget {BUDGET:.0f} ms (PAL 50 Hz)\n")
    print(f"{'part':6} | {'median ms lo..hi':>17} | {'p95 hi':>7} | {'Minsn':>6} | {'imiss':>6} | {'dmiss':>6}")
    tot_lo, tot_hi = [0.0] * len(frames), [0.0] * len(frames)
    for j, part in enumerate(("core", "gpu", "spu")):
        lo = [ms(cyc(f[j], 0)) for f in frames]
        hi = [ms(cyc(f[j], 1)) for f in frames]
        for i in range(len(frames)):
            tot_lo[i] += lo[i]; tot_hi[i] += hi[i]
        ins = statistics.median(f[j][idx["insn"]] for f in frames) / 1e6
        im = statistics.median(f[j][idx["imiss"]] for f in frames)
        dm = statistics.median(f[j][idx["dmiss"]] for f in frames)
        p95 = sorted(hi)[int(0.95 * (len(hi) - 1))]
        print(f"{part:6} | {statistics.median(lo):7.1f}..{statistics.median(hi):<8.1f} | {p95:7.1f} | "
              f"{ins:6.2f} | {im:6.0f} | {dm:6.0f}")
    p95 = sorted(tot_hi)[int(0.95 * (len(tot_hi) - 1))]
    print(f"{'TOTAL':6} | {statistics.median(tot_lo):7.1f}..{statistics.median(tot_hi):<8.1f} | {p95:7.1f} |")
    over = sum(1 for t in tot_hi if t > BUDGET)
    print(f"\nframes over {BUDGET:.0f} ms (high estimate): {over}/{len(frames)}")
    # per 250-frame window, to tell menus / loading / gameplay apart
    print("\nwindow    | total ms lo..hi (median)")
    for w in range(0, len(frames), 250):
        sl = slice(w, w + 250)
        print(f"{first + w:5}-{first + min(w + 250, len(frames)) - 1:<5}| "
              f"{statistics.median(tot_lo[sl]):5.1f}..{statistics.median(tot_hi[sl]):<5.1f}")


if __name__ == "__main__":
    main(sys.argv[1] if len(sys.argv) > 1 else "/work/build/c2cprof",
         int(sys.argv[2]) if len(sys.argv) > 2 else 0)
