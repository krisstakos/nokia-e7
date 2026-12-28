#!/usr/bin/env python3
"""
Turn build/sm64prof/{insn,frames}.csv into an E7 frame-time estimate.

  python3 analyze.py /work/build/sm64prof

insn.csv holds cumulative counters at each marker:
  0 frame start  1 gfx_run begin  2 gfx_run end  3 audio begin  4 audio end
Sections per frame:
  game   = m0 -> m1   (game logic + display-list build)
  gfx    = m1 -> m2   (gfx_pc: CPU T&L, combiner, VBO fill; GL calls are stubs)
  audio  = m3 -> m4   (N64 audio synthesis)
  other  = everything else (m2 -> m3, m4 -> next m0)

Cycle model for an ARM1136JF-S + VFP11 (low / high per instruction class):
penalties are guesses, not measured.  The E7's ARM11 runs at 680 MHz.
"""
import csv, statistics, sys, os

MHZ = 680
COST = {          # (low, high) cycles
    "alu": (1.0, 1.0),
    "mul": (2.0, 3.0),
    "load": (1.0, 2.0),        # load-use interlock on ~half
    "store": (1.0, 1.0),
    "ldm": (1.0, 1.0),         # plus ldstm_regs below
    "stm": (1.0, 1.0),
    "ldstm_regs": (0.5, 0.5),  # 2 regs/cycle on the 64-bit bus
    "branch": (1.3, 2.5),      # predicted vs. some mispredicts (5-7 cycle flush)
    "varith": (1.5, 4.0),      # VFP11: issue 1, latency 4 (dependency chains in T&L)
    "vdiv": (15.0, 19.0),      # FDIVS/FSQRTS
    "vldst": (1.0, 2.0),
    "vmov": (2.0, 4.0),        # ARM<->VFP transfers (softfp ABI does many)
    "imiss": (40.0, 80.0),     # line fill from SDRAM, no L2 assumed
    "dmiss": (40.0, 80.0),
}
CLASSES = list(COST)
SECTIONS = ["game", "gfx", "audio", "other"]


def load_markers(path):
    rows = []
    with open(path) as f:
        r = csv.reader(f)
        hdr = next(r)
        for row in r:
            rows.append((int(row[0]), dict(zip(hdr[1:], map(int, row[1:])))))
    return rows


def diff(a, b):
    return {k: b[k] - a[k] for k in a}


def per_frame_sections(rows):
    """yield dict section -> counter-delta, one per complete frame"""
    frames = []
    i = 0
    n = len(rows)
    while i < n and rows[i][0] != 0:
        i += 1
    while i + 5 < n:
        m = [rows[i + k] for k in range(6)]
        ids = [x[0] for x in m]
        if ids != [0, 1, 2, 3, 4, 0]:
            # resync on the next frame start
            i += 1
            while i < n and rows[i][0] != 0:
                i += 1
            continue
        c = [x[1] for x in m]
        game = diff(c[0], c[1])
        gfx = diff(c[1], c[2])
        audio = diff(c[3], c[4])
        other = {k: diff(c[2], c[3])[k] + diff(c[4], c[5])[k] for k in c[0]}
        frames.append({"game": game, "gfx": gfx, "audio": audio, "other": other})
        i += 5
    return frames


def cycles(d, which):
    return sum(d.get(k, 0) * COST[k][which] for k in CLASSES)


def ms(cyc):
    return cyc / (MHZ * 1000.0)


def pct(xs, p):
    xs = sorted(xs)
    return xs[min(len(xs) - 1, int(round(p / 100.0 * (len(xs) - 1))))]


def main(d):
    rows = load_markers(os.path.join(d, "insn.csv"))
    frames = per_frame_sections(rows)
    meta = list(csv.DictReader(open(os.path.join(d, "frames.csv"))))
    # marker frame i corresponds to frames.csv row i (both start at the first produce_one_frame)
    nf = min(len(frames), len(meta))
    LEVELS = {1: "intro/title", 5: "Cool Cool Mountain", 4: "Big Boo's Haunt",
              7: "Hazy Maze Cave", 12: "Jolly Roger Bay", 24: "Whomp's Fortress",
              30: "Bowser 1", 6: "Castle inside", 16: "Castle grounds", 9: "Bob-omb Battlefield"}

    by_level = {}
    for i in range(nf):
        lvl = int(meta[i]["level"])
        by_level.setdefault(lvl, []).append(i)

    print(f"{nf} frames analysed, CPU {MHZ} MHz, budget 33.3 ms (30 fps)\n")
    print("Per level: median [p95] ms per frame, low..high cost model")
    print(f"{'level':22} {'n':>5} | {'game':>13} | {'gfx T&L':>13} | {'audio':>11} | {'other':>9} | {'TOTAL':>22} | Minsn")
    allrows = []
    for lvl, idx in sorted(by_level.items(), key=lambda kv: -len(kv[1])):
        if len(idx) < 50:
            continue
        sec_lo = {s: [ms(cycles(frames[i][s], 0)) for i in idx] for s in SECTIONS}
        sec_hi = {s: [ms(cycles(frames[i][s], 1)) for i in idx] for s in SECTIONS}
        tot_lo = [sum(sec_lo[s][j] for s in SECTIONS) for j in range(len(idx))]
        tot_hi = [sum(sec_hi[s][j] for s in SECTIONS) for j in range(len(idx))]
        insn = [sum(frames[i][s]["insn"] for s in SECTIONS) / 1e6 for i in idx]
        def rng(s):
            return f"{statistics.median(sec_lo[s]):5.1f}..{statistics.median(sec_hi[s]):<5.1f}"
        name = f"{lvl} {LEVELS.get(lvl, '')}"[:22]
        print(f"{name:22} {len(idx):5} | {rng('game'):>13} | {rng('gfx'):>13} | {rng('audio'):>11} | "
              f"{statistics.median(sec_lo['other']):4.1f}..{statistics.median(sec_hi['other']):<4.1f}| "
              f"{statistics.median(tot_lo):5.1f}..{statistics.median(tot_hi):<5.1f} [{pct(tot_hi, 95):5.1f}] | "
              f"{statistics.median(insn):4.1f}")
        allrows.append((lvl, idx))

    # instruction mix + miss rates over gameplay frames (skip intro)
    tot = {k: 0 for k in frames[0]["game"]}
    sec_tot = {s: {k: 0 for k in frames[0]["game"]} for s in SECTIONS}
    for lvl, idx in allrows:
        if lvl == 1:
            continue
        for i in idx:
            for s in SECTIONS:
                for k, v in frames[i][s].items():
                    tot[k] += v
                    sec_tot[s][k] += v
    print("\nGameplay instruction mix (share of instructions):")
    print("  " + "  ".join(f"{k}={100.0 * tot[k] / tot['insn']:.1f}%" for k in
                           ["alu", "load", "store", "ldm", "stm", "branch", "mul", "varith", "vdiv", "vldst", "vmov"]))
    print(f"  I-miss/insn {1000.0 * tot['imiss'] / tot['insn']:.1f} per 1k   "
          f"D-miss/access {100.0 * tot['dmiss'] / max(1, tot['daccess']):.2f}%   "
          f"D-access/insn {tot['daccess'] / tot['insn']:.2f}")
    for s in SECTIONS:
        t = sec_tot[s]
        lo, hi = cycles(t, 0), cycles(t, 1)
        miss_hi = (t["imiss"] + t["dmiss"]) * COST["imiss"][1]
        print(f"  {s:6} share of high-est cycles {100.0 * hi / sum(cycles(sec_tot[x], 1) for x in SECTIONS):5.1f}%"
              f"   cache-miss share of its cycles {100.0 * miss_hi / max(1, hi):4.1f}%")

    # GPU/memory side
    print("\nGPU workload per frame (median [p95]) and memory:")
    print(f"{'level':22} | {'draws':>9} | {'tris':>11} | {'VBO KB':>11} | {'tex up KB':>9} | {'tex res MB':>10} | {'heap MB':>7} | {'pool free MB':>12}")
    for lvl, idx in allrows:
        def col(c, scale=1.0):
            v = [float(meta[i][c]) / scale for i in idx]
            return statistics.median(v), pct(v, 95)
        dc, tr, vb = col("draw_calls"), col("triangles"), col("vbo_bytes", 1024)
        tu, tres = col("tex_upload_bytes", 1024), col("tex_resident_bytes", 1048576)
        heap, pool = col("heap_bytes", 1048576), col("pool_free", 1048576)
        name = f"{lvl} {LEVELS.get(lvl, '')}"[:22]
        print(f"{name:22} | {dc[0]:4.0f} [{dc[1]:3.0f}] | {tr[0]:5.0f} [{tr[1]:4.0f}] | {vb[0]:5.0f} [{vb[1]:4.0f}] | "
              f"{tu[0]:4.0f} [{tu[1]:3.0f}]| {tres[1]:10.2f} | {heap[1]:7.1f} | {pool[0]:12.2f}")
    mx = max(range(nf), key=lambda i: int(meta[i]["tex_upload_bytes"]))
    print(f"\nworst texture-upload frame: #{mx} level {meta[mx]['level']} "
          f"{int(meta[mx]['tex_uploads'])} uploads, {int(meta[mx]['tex_upload_bytes']) / 1024:.0f} KB")


if __name__ == "__main__":
    main(sys.argv[1] if len(sys.argv) > 1 else "/work/build/sm64prof")
