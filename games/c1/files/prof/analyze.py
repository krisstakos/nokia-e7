#!/usr/bin/env python3
"""
Turn build/c1prof/{insn,frames}.csv into an E7 frame-time estimate for c1.

  python3 sources/c1/prof/analyze.py build/c1prof

insn.csv holds cumulative counters at each marker. GLUpdate runs the markers in
the order 1 (GL begin), 2 (before gfx), 3 (gfx begin), 4 (gfx end), 0 (frame end):
  game   = 0 -> next 1   game logic + the software vertex transform (it runs
                         inside the frame, before GLUpdate)
  audio  = 1 -> 2        engine audio update, SFX mixing, pacing
  upload = 2 -> 3        texture bookkeeping
  gfx    = 3 -> 4        walking the ordering table, emitting vertices
  tail   = 4 -> 0        overlays, fades, buffer swap call
GL driver time and GPU time are NOT included (calls are stubs): this is the CPU
side only. The cycle model is the one from games/sm64/prof/analyze.py; its
penalties are guesses, not measurements. The E7's ARM11 runs at 680 MHz.
"""
import csv, statistics, sys, os

MHZ = 680
COST = {
    "alu": (1.0, 1.0), "mul": (2.0, 3.0), "load": (1.0, 2.0), "store": (1.0, 1.0),
    "ldm": (1.0, 1.0), "stm": (1.0, 1.0), "ldstm_regs": (0.5, 0.5),
    "branch": (1.3, 2.5), "varith": (1.5, 4.0), "vdiv": (15.0, 19.0),
    "vldst": (1.0, 2.0), "vmov": (2.0, 4.0), "imiss": (40.0, 80.0), "dmiss": (40.0, 80.0),
}
CLASSES = list(COST)
SECTIONS = ["game", "audio", "upload", "gfx", "tail"]
LEVELS = {25: "title/menus", 56: "intro", 9: "N. Sanity Beach"}


def load(path):
    rows = []
    with open(path) as f:
        r = csv.reader(f)
        hdr = next(r)
        for row in r:
            rows.append((int(row[0]), dict(zip(hdr[1:], map(int, row[1:])))))
    return rows


def diff(a, b):
    return {k: b[k] - a[k] for k in a}


def frames_from(rows):
    out, i, n = [], 0, len(rows)
    while i < n and rows[i][0] != 0:
        i += 1
    # now at a frame end (0); expect 1,2,3,4,0 repeating
    while i + 5 < n:
        ids = [rows[i + k][0] for k in range(6)]
        if ids != [0, 1, 2, 3, 4, 0]:
            i += 1
            while i < n and rows[i][0] != 0:
                i += 1
            continue
        c = [rows[i + k][1] for k in range(6)]
        out.append({"game": diff(c[0], c[1]), "audio": diff(c[1], c[2]),
                    "upload": diff(c[2], c[3]), "gfx": diff(c[3], c[4]),
                    "tail": diff(c[4], c[5])})
        i += 5
    return out


def cycles(d, which):
    return sum(d.get(k, 0) * COST[k][which] for k in CLASSES)


def ms(c):
    return c / (MHZ * 1000.0)


def pct(xs, p):
    xs = sorted(xs)
    return xs[min(len(xs) - 1, int(round(p / 100.0 * (len(xs) - 1))))]


def main(d):
    frames = frames_from(load(os.path.join(d, "insn.csv")))
    meta = list(csv.DictReader(open(os.path.join(d, "frames.csv"))))
    nf = min(len(frames), len(meta))
    by = {}
    for i in range(nf):
        by.setdefault(int(meta[i]["lid"]), []).append(i)
    print(f"{nf} frames analysed, CPU {MHZ} MHz, budget 33.3 ms (30 fps), CPU side only\n")
    print(f"{'level':20} {'n':>5} | {'game':>11} | {'audio':>11} | {'gfx emit':>11} | {'other':>9} | "
          f"{'TOTAL ms low..high':>20} [p95 high] | Minsn")
    keep = []
    for lid, idx in sorted(by.items(), key=lambda kv: -len(kv[1])):
        if len(idx) < 30:
            continue
        lo = {s: [ms(cycles(frames[i][s], 0)) for i in idx] for s in SECTIONS}
        hi = {s: [ms(cycles(frames[i][s], 1)) for i in idx] for s in SECTIONS}
        tl = [sum(lo[s][j] for s in SECTIONS) for j in range(len(idx))]
        th = [sum(hi[s][j] for s in SECTIONS) for j in range(len(idx))]
        ins = [sum(frames[i][s]["insn"] for s in SECTIONS) / 1e6 for i in idx]
        med = lambda x: statistics.median(x)
        rg = lambda s: f"{med(lo[s]):4.1f}..{med(hi[s]):<5.1f}"
        oth_l = med([lo['upload'][j] + lo['tail'][j] for j in range(len(idx))])
        oth_h = med([hi['upload'][j] + hi['tail'][j] for j in range(len(idx))])
        print(f"{(str(lid) + ' ' + LEVELS.get(lid, ''))[:20]:20} {len(idx):5} | {rg('game'):>11} | "
              f"{rg('audio'):>11} | {rg('gfx'):>11} | {oth_l:3.1f}..{oth_h:<4.1f}| "
              f"{med(tl):6.1f}..{med(th):<6.1f}          [{pct(th, 95):5.1f}] | {med(ins):5.1f}")
        keep.append((lid, idx, th))
    print("\nGL workload per frame (median [p95]) and memory:")
    print(f"{'level':20} | {'draws':>10} | {'tris':>12} | {'tex up KB':>10} | {'GL state':>10} | {'heap MB':>7}")
    for lid, idx, _ in keep:
        def col(c, scale=1.0):
            v = [float(meta[i][c]) / scale for i in idx]
            return statistics.median(v), pct(v, 95)
        dr, ve, tu, st, hp = col("draws"), col("verts", 3), col("tex_upload_bytes", 1024), \
            col("gl_state_calls"), col("heap_bytes", 1048576)
        print(f"{(str(lid) + ' ' + LEVELS.get(lid, ''))[:20]:20} | {dr[0]:4.0f} [{dr[1]:3.0f}] | "
              f"{ve[0]:5.0f} [{ve[1]:5.0f}] | {tu[0]:4.0f} [{tu[1]:4.0f}] | {st[0]:4.0f} [{st[1]:3.0f}] | {hp[1]:7.1f}")
    worst = max(range(nf), key=lambda i: sum(cycles(frames[i][s], 1) for s in SECTIONS))
    print(f"\nworst frame: #{worst} lid {meta[worst]['lid']}, "
          f"{ms(sum(cycles(frames[worst][s], 1) for s in SECTIONS)):.1f} ms high estimate")


if __name__ == "__main__":
    main(sys.argv[1] if len(sys.argv) > 1 else "build/c1prof")
