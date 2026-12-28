#!/usr/bin/env python3
"""
GoldenEye 007 E7 CPU estimate from a geprof run (e7/prof/run.sh).

  python3 analyze.py build/geprof          per-thread cost
  python3 analyze.py build/geprof --hot    hottest functions (GEPROF_HOT=1 run)

The qemu plugin (sources/c1/prof/e7insn.c) keeps counters per guest thread and,
each time a marker function runs, writes the counters of the thread that ran
it. Each marker belongs to one thread, so consecutive rows of the same marker
give that thread's cost per period:

  5 dynGetMasterDisplayList  game thread      per game frame
  6 audioSetNextBuffer       audio thread     per audio block
  7 osSpTaskStartGo          scheduler thread per RSP task
  8 __scHandleRetrace        scheduler thread per VI retrace (counted only)
  0/1 render begin/end       host thread      around each portRenderWorkerPoll
  2 present                  host thread      per presented frame (the swap,
                                              inside the poll)
  3 stage                    host thread      first frame in the level

Only rows after the stage marker count (the level window: Dam, or the
GEPROF_MP split-screen match). Threads without a
marker (VI/PI/idle threads) are not measured; they block almost all the time.
The game, audio and host threads run concurrently on the PC, but the E7 has
one core: the sum is the CPU time per game frame.

Cycle model: the sm64/c1 one (ARM1136JF-S + VFP11 at 680 MHz, low/high).
GPU time is not modelled; frames.csv gives draws/triangles/upload bytes.
"""
import csv, os, statistics, sys

MHZ = 680
COST = {
    "alu": (1.0, 1.0), "mul": (2.0, 3.0), "load": (1.0, 2.0), "store": (1.0, 1.0),
    "ldm": (1.0, 1.0), "stm": (1.0, 1.0), "ldstm_regs": (0.5, 0.5), "branch": (1.3, 2.5),
    "varith": (1.5, 4.0), "vdiv": (15.0, 19.0), "vldst": (1.0, 2.0), "vmov": (2.0, 4.0),
    "imiss": (40.0, 80.0), "dmiss": (40.0, 80.0),
}
GAME, AUDIO, SCHED, RBEG, REND, PRESENT, STAGE, DONE, RETRACE = 5, 6, 7, 0, 1, 2, 3, 4, 8


def load(path):
    rows = []
    with open(path) as f:
        r = csv.reader(f)
        hdr = next(r)
        for row in r:
            # threads write rows unsynchronised; drop the odd torn line
            if len(row) != len(hdr) or not all(x.isdigit() for x in row):
                continue
            rows.append((int(row[0]), dict(zip(hdr[1:], map(int, row[1:])))))
    return rows


def diff(a, b):
    return {k: b[k] - a[k] for k in a}


def cyc(d, w):
    return sum(d.get(k, 0) * COST[k][w] for k in COST)


def ms(c):
    return c / (MHZ * 1000.0)


def pct(xs, p):
    xs = sorted(xs)
    return xs[min(len(xs) - 1, int(round(p / 100.0 * (len(xs) - 1))))]


def periods(rows, mid, start):
    """deltas between consecutive rows of marker mid, for periods ending after row index start"""
    out, prev = [], None
    for i, (m, c) in enumerate(rows):
        if m != mid:
            continue
        if prev is not None and i > start:
            out.append(diff(prev, c))
        prev = c
    return out


def total(ds):
    t = {k: 0 for k in COST}
    t["insn"] = t["daccess"] = 0
    for d in ds:
        for k in t:
            t[k] += d.get(k, 0)
    return t


def describe(name, t, n):
    lo, hi = ms(cyc(t, 0)) / n, ms(cyc(t, 1)) / n
    miss = (t["imiss"] + t["dmiss"]) * COST["imiss"][1]
    vfp = t["varith"] + t["vdiv"] + t["vldst"] + t["vmov"]
    return (f"  {name:9} {lo:6.1f}..{hi:<6.1f} {t['insn'] / n / 1e6:6.2f}  "
            f"{1000 * t['imiss'] / max(1, t['insn']):5.1f}  {100 * t['dmiss'] / max(1, t['daccess']):5.1f}%  "
            f"{100 * miss / max(1, cyc(t, 1)):5.1f}%  {100 * vfp / max(1, t['insn']):5.1f}%"), lo, hi


def main(d):
    rows = load(os.path.join(d, "insn.csv"))
    stage = next((i for i, (m, _) in enumerate(rows) if m == STAGE), None)
    if stage is None:
        sys.exit("no stage marker: the run never reached the level")
    end = next((i for i, (m, _) in enumerate(rows) if m == DONE), len(rows))
    rows = rows[:end]

    game = periods(rows, GAME, stage)
    audio = periods(rows, AUDIO, stage)
    sched = periods(rows, SCHED, stage)
    present = periods(rows, PRESENT, stage)
    render = []   # each poll that drew (the swap, marker 2, runs inside it)
    for i in range(stage + 1, len(rows) - 1):
        if rows[i][0] == RBEG:
            j = next((k for k in range(i + 1, min(len(rows), i + 400)) if rows[k][0] == REND), None)
            if j is not None:
                render.append(diff(rows[i][1], rows[j][1]))
    n = len(game)
    if not n:
        sys.exit("no game frames after the stage marker")

    vis = sum(1 for m, _ in rows[stage:] if m == RETRACE)
    print(f"Level window: {n} game frames, {len(present)} presents, {len(audio)} audio blocks, "
          f"{len(sched)} RSP tasks, {vis / n:.1f} VI retraces per game frame; ARM11 {MHZ} MHz")
    if vis / n > 10:
        print("  ** GE_DETERM run: the scheduler spins out retraces while it waits (each polls input"
              " and wakes the game thread);\n     sched and game are inflated. Use a run without GEPROF_DETERM"
              " for the phone estimate.")
    print()
    print("CPU per game frame (all threads' work divided by the game frames in the window)")
    print(f"  {'thread':9} {'ms lo..hi':>13} {'Minsn':>6}  {'I/1k':>5}  {'D-miss':>6}  {'misscy':>6}  {'VFP':>6}")
    lines = [("game", total(game)), ("audio", total(audio)), ("sched", total(sched)),
             ("host", total(present))]
    slo = shi = 0.0
    for name, t in lines:
        s, lo, hi = describe(name, t, n)
        slo += lo
        shi += hi
        print(s)
    print(f"  {'TOTAL':9} {slo:6.1f}..{shi:<6.1f}  -> {1000 / shi:4.1f}..{1000 / slo:4.1f} game fps if CPU-bound")
    print("  (host = the Qt-thread stand-in: the fast3d interpreter (CPU T&L, combiner, VBO fill),"
          " swap, events; GL calls are counting stubs)")

    gh = [ms(cyc(f, 1)) for f in game]
    print(f"\nGame thread per frame (high model): median {statistics.median(gh):.1f} ms, "
          f"p95 {pct(gh, 95):.1f}, max {max(gh):.1f}")
    rh = [ms(cyc(f, 1)) for f in render if f["insn"] > 1000]
    if rh:
        print(f"Render per drawn frame (high model): median {statistics.median(rh):.1f} ms, "
              f"p95 {pct(rh, 95):.1f}, max {max(rh):.1f}")
    if audio:
        ah = [ms(cyc(f, 1)) for f in audio]
        print(f"Audio per block (high model): median {statistics.median(ah):.2f} ms, "
              f"{len(audio) / n:.2f} blocks per game frame")

    meta = [m for m in csv.DictReader(open(os.path.join(d, "frames.csv"))) if m["stage"] == "1"]
    if meta:
        print("\nGL work per presented frame in the level, median [p95]")
        cols = ["draws", "tris", "vbo_bytes", "programs", "tex_binds", "uniforms", "tex_uploads",
                "tex_upload_bytes", "fb_binds", "gl_calls"]
        for c in cols:
            v = [float(m[c]) for m in meta]
            sc = 1024.0 if c.endswith("bytes") else 1.0
            unit = " KB" if sc > 1 else ""
            print(f"  {c:17} {statistics.median(v) / sc:8.0f} [{pct(v, 95) / sc:6.0f}]{unit}")


def hot(d, top=40):
    """hot.csv (va,insns,execs,imiss,dmiss per translated block) by function;
    cycles as in sources/SpaghettiKart/e7/prof/hot.py: 1.4/insn + 60/miss"""
    import bisect, collections
    addrs, names = [], []
    for line in open(os.path.join(d, "syms.txt"), errors="replace"):
        parts = line.rstrip("\n").split(" ", 2)
        if len(parts) == 3 and parts[1] in "tTwW":
            addrs.append(int(parts[0], 16))
            names.append(parts[2])
    fn = collections.defaultdict(lambda: [0, 0, 0])
    for line in open(os.path.join(d, "hot.csv")):
        va, n, ex, im, dm = line.split(",")
        i = bisect.bisect_right(addrs, int(va, 16)) - 1
        f = fn[names[i] if i >= 0 else "?"]
        f[0] += int(n) * int(ex)
        f[1] += int(im)
        f[2] += int(dm)
    frames = max(1, sum(1 for m in csv.DictReader(open(os.path.join(d, "frames.csv"))) if m["stage"] == "1"))
    cy = {k: v[0] * 1.4 + (v[1] + v[2]) * 60 for k, v in fn.items()}
    tot = sum(cy.values())
    print(f"{frames} level frames; est. {tot / (MHZ * 1e3) / frames:.1f} ms/frame CPU, all threads\n")
    print(f"{'%':>5} {'ms/fr':>6} {'Minsn/fr':>8} {'miss%':>5}  function")
    acc = 0
    for name, c in sorted(cy.items(), key=lambda kv: -kv[1])[:top]:
        v = fn[name]
        acc += c
        print(f"{100 * c / tot:5.1f} {c / (MHZ * 1e3) / frames:6.2f} {v[0] / 1e6 / frames:8.3f} "
              f"{100 * (v[1] + v[2]) * 60 / max(1, c):5.0f}  {name[:100]}")
    print(f"\ntop {top}: {100 * acc / tot:.1f}%")


if __name__ == "__main__":
    a = [x for x in sys.argv[1:] if x != "--hot"]
    (hot if "--hot" in sys.argv else main)(a[0] if a else "/work/build/geprof")
