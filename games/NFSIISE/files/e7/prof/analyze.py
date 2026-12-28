#!/usr/bin/env python3
"""
NFSIISE on the Nokia E7: frame time estimate from the qemu profile runs.

  python3 analyze.py build/nfs2prof [fps30 fps60]

Each run dir (run.sh <frames> <frame ms> <tag>) has
  insn.csv    the plugin's counters (all threads summed) at the end of every frame
  frames.csv  the GL workload of every frame (prof_host.cpp)
  hot.csv     per-block counts over the measured race frames
Race frames: from 150 frames after the race showed up (past the countdown).

CPU: the ARM1136JF-S + VFP11 cycle model of the c1/sm64/SpaghettiKart profilers
at 680 MHz (low .. high). The game's simulation runs at 60 Hz whatever the frame
rate, so frame cost = render + ticks x sim: the 30 fps run (2 ticks/frame) and
the 60 fps run (1 tick/frame) give both parts.
GPU: the BCM2727 (VideoCore III) range model of SpaghettiKart/e7/prof/gpu.py,
plus the GL driver's CPU time per draw call.
"""
import bisect, collections, csv, os, statistics, sys

MHZ = 680
COST = {
    "alu": (1.0, 1.0), "mul": (2.0, 3.0), "load": (1.0, 2.0), "store": (1.0, 1.0),
    "ldm": (1.0, 1.0), "stm": (1.0, 1.0), "ldstm_regs": (0.5, 0.5), "branch": (1.3, 2.5),
    "varith": (1.5, 4.0), "vdiv": (15.0, 19.0), "vldst": (1.0, 2.0), "vmov": (2.0, 4.0),
    "imiss": (40.0, 80.0), "dmiss": (40.0, 80.0),
    "smiss": (1.0, 10.0),   # store miss: into the write buffer (no line fill)
}
GLO = dict(frag=3.3e-9, samp=1.5e-9, tri=100e-9, vert=20e-9, upload=5e-9, draw=15e-6)
GHI = dict(frag=6.7e-9, samp=3.0e-9, tri=200e-9, vert=40e-9, upload=10e-9, draw=50e-6)
# the Qt frontend's part, not in the profile: ~13 touch buttons (cached textures,
# one draw each) and its own GL state save/restore
OVERLAY_DRAWS = 13
OVERLAY_FRAGS = 13 * 60 * 44
OVERLAY_CPU_MS = (0.3, 0.8)


def cyc(d, w):
    return sum(d.get(k, 0) * COST[k][w] for k in COST)


def ms(c):
    return c / (MHZ * 1000.0)


def med(xs):
    return statistics.median(xs) if xs else 0.0


def p95(xs):
    xs = sorted(xs)
    return xs[min(len(xs) - 1, int(round(0.95 * (len(xs) - 1))))] if xs else 0.0


def load(run):
    with open(os.path.join(run, "insn.csv")) as f:
        r = csv.reader(f)
        hdr = next(r)[1:]
        marks = [dict(zip(hdr, map(int, row[1:]))) for row in r if row[0] == "0"]
    with open(os.path.join(run, "frames.csv")) as f:
        frames = list(csv.DictReader(f))
    out = []
    for k in range(1, min(len(marks), len(frames))):
        fr = frames[k]
        if fr["racing"] != "1" or int(fr["race_frame"]) < 150:
            continue
        d = {c: marks[k][c] - marks[k - 1][c] for c in marks[k]}
        out.append((d, fr))
    return out


def is_harness(n):
    """profile-only work: the counting GL functions (the phone's driver time is modelled
    separately), the virtual clock and the generated GL stubs"""
    return (n.startswith("gl") or n.startswith("vnow") or n.startswith("wait_until") or n.startswith("kick")
            or "clock_gettime" in n or n.startswith("__wrap_SDL_GetTicks") or n.startswith("tri_area")
            or n.startswith("e7prof_"))


def harness_ms(run, frames):
    """per-frame cost of the harness over the hot-profiled frames (low, high)"""
    path = os.path.join(run, "hot.csv")
    if not os.path.exists(path) or not frames:
        return 0.0, 0.0
    addrs, names = [], []
    for line in open(os.path.join(run, "syms.txt"), errors="replace"):
        p = line.rstrip("\n").split(" ", 2)
        if len(p) == 3 and p[1] in "tTwW":
            addrs.append(int(p[0], 16)); names.append(p[2])
    ins = miss = 0
    for line in open(path):
        va, n, ex, im, dm = line.split(",")
        i = bisect.bisect_right(addrs, int(va, 16)) - 1
        if i >= 0 and is_harness(names[i]):
            ins += int(n) * int(ex); miss += int(im) + int(dm)
    lo = (ins * 1.0 + miss * 40) / frames
    hi = (ins * 1.6 + miss * 80) / frames
    return ms(lo), ms(hi)


def summarize(name, rows, run=None):
    hlo, hhi = harness_ms(run, len(rows)) if run else (0.0, 0.0)
    lo = [ms(cyc(d, 0)) - hlo for d, _ in rows]
    hi = [ms(cyc(d, 1)) - hhi for d, _ in rows]
    ins = [d["insn"] for d, _ in rows]
    im = [d["imiss"] for d, _ in rows]
    dm = [d["dmiss"] for d, _ in rows]
    sm = [d.get("smiss", 0) for d, _ in rows]
    g = lambda k: [float(fr[k]) for _, fr in rows]
    print(f"{name}: {len(rows)} race frames")
    print(f"  CPU  insns/frame {med(ins)/1e6:.2f} M   I-miss {med(im)/1e3:.1f} k   D-miss {med(dm)/1e3:.1f} k   store-miss {med(sm)/1e3:.1f} k")
    print(f"  CPU  ms/frame    {med(lo):.1f} .. {med(hi):.1f}   (p95 {p95(lo):.1f} .. {p95(hi):.1f})"
          f"   [profile harness taken out: {hlo:.1f} .. {hhi:.1f}]")
    print(f"  GL   draws {med(g('draws')):.0f}  tris {med(g('tris')):.0f}  verts {med(g('verts')):.0f}"
          f"  Mfrags {med(g('frags'))/1e6:.2f}  tex/frag {med(g('tex_samples'))/max(1,med(g('frags'))):.2f}"
          f"  upload KB {med(g('tex_upload_bytes'))/1024:.1f}  fb {rows[0][1]['fb_w']}x{rows[0][1]['fb_h']}")
    vt = [float(fr["vt"]) for _, fr in rows]
    ticks = (vt[-1] - vt[0]) / (len(vt) - 1) / (1000.0 / 60)
    print(f"  game ticks/frame {ticks:.2f} (virtual time {ticks * 1000 / 60:.1f} ms per frame)")
    mean = lambda xs: sum(xs) / len(xs)
    return dict(ticks=ticks, mlo=mean(lo), mhi=mean(hi), lo=med(lo), hi=med(hi), lo95=p95(lo), hi95=p95(hi),
                draws=med(g("draws")), tris=med(g("tris")), verts=med(g("verts")),
                frags=med(g("frags")), samp=med(g("tex_samples")), up=med(g("tex_upload_bytes")),
                frags95=p95(g("frags")), tris95=p95(g("tris")))


def split(a, b, w):
    """mean frame cost = render + ticks x tick, from the two runs' tick rates"""
    ca, cb = a["m" + w], b["m" + w]
    tick = (ca - cb) / (a["ticks"] - b["ticks"])
    return tick, cb - b["ticks"] * tick


def gpu_ms(s, c, p95_=False):
    frags = (s["frags95"] if p95_ else s["frags"]) + OVERLAY_FRAGS
    tris = s["tris95"] if p95_ else s["tris"]
    extra = max(0.0, s["samp"] - s["frags"])
    return 1e3 * (frags * c["frag"] + extra * c["samp"] + tris * c["tri"] + s["verts"] * c["vert"])


def driver_ms(s, c):
    return 1e3 * ((s["draws"] + OVERLAY_DRAWS) * c["draw"] + s["up"] * c["upload"])


def hot(run, top=25):
    path = os.path.join(run, "hot.csv")
    if not os.path.exists(path):
        return
    addrs, names = [], []
    for line in open(os.path.join(run, "syms.txt"), errors="replace"):
        p = line.rstrip("\n").split(" ", 2)
        if len(p) == 3 and p[1] in "tTwW":
            addrs.append(int(p[0], 16)); names.append(p[2])
    fn = collections.defaultdict(lambda: [0, 0, 0])
    for line in open(path):
        va, n, ex, im, dm = line.split(",")
        i = bisect.bisect_right(addrs, int(va, 16)) - 1
        f = fn[names[i] if i >= 0 else "?"]
        f[0] += int(n) * int(ex); f[1] += int(im); f[2] += int(dm)
    est = {k: v[0] * 1.4 + (v[1] + v[2]) * 60 for k, v in fn.items()}
    tot = sum(est.values())
    print(f"\nhottest functions ({run}), share of CPU cycles (1.4 cyc/insn + 60/miss):")
    for k in sorted(est, key=est.get, reverse=True)[:top]:
        v = fn[k]
        print(f"  {100*est[k]/tot:5.1f}%  {v[0]/1e6:9.1f} M insn  {v[1]/1e3:7.1f} k im  {v[2]/1e3:7.1f} k dm  {k[:70]}")


def main():
    base = sys.argv[1] if len(sys.argv) > 1 else "build/nfs2prof"
    tags = sys.argv[2:] or ["fps30", "fps60"]
    S = {}
    for t in tags:
        rows = load(os.path.join(base, t))
        if rows:
            S[t] = summarize(t, rows, os.path.join(base, t))
    if not S:
        print("no race frames"); return
    print()
    if "fps30" in S and "fps60" in S:
        a, b = S["fps30"], S["fps60"]
        for w in ("lo", "hi"):
            tick, rend = split(a, b, w)
            print(f"  split ({'low' if w == 'lo' else 'high'}): per 60 Hz tick {tick:.1f} ms, per rendered frame {rend:.1f} ms")
    print("\nE7 estimate per frame (CPU = game + render + mixer + GL driver + Qt overlay; GPU runs in parallel)")
    for t, s in S.items():
        dl, dh = driver_ms(s, GLO), driver_ms(s, GHI)
        cl, ch = s["lo"] + dl + OVERLAY_CPU_MS[0], s["hi"] + dh + OVERLAY_CPU_MS[1]
        gl, gh = gpu_ms(s, GLO), gpu_ms(s, GHI)
        print(f"  {t}: CPU {cl:.1f} .. {ch:.1f} ms (driver {dl:.1f} .. {dh:.1f})   GPU {gl:.1f} .. {gh:.1f} ms"
              f"   -> frame {max(cl, gl):.1f} .. {max(ch, gh):.1f} ms")
    if "fps30" in S and "fps60" in S:
        a, b = S["fps30"], S["fps60"]
        print("\n  fps the phone holds (sim at 60 Hz, n ticks per frame; 60 Hz display, vsync):")
        for w, c, o in (("lo", GLO, 0), ("hi", GHI, 1)):
            tick, rend = split(a, b, w)
            rend += driver_ms(b, c) + OVERLAY_CPU_MS[o]
            gpu = gpu_ms(b, c)
            for n in (1, 2, 3):
                need = 1000.0 * n / 60
                cpu = rend + n * tick
                fr = max(cpu, gpu)
                ok = "holds" if fr <= need else "misses"
                print(f"    {'optimistic' if w == 'lo' else 'pessimistic'}: {60/n:4.0f} fps needs {need:5.1f} ms,"
                      f" frame {fr:5.1f} ms (CPU {cpu:.1f}, GPU {gpu:.1f}) {ok}")
    for t in S:
        hot(os.path.join(base, t))
        break


if __name__ == "__main__":
    main()
