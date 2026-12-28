#!/usr/bin/env python3
"""
PaperBoat E7 frame-time estimate from a run dir with insn.csv + frames.csv.

  python3 analyze.py build/pbprof/run-demo [--by-map]

insn.csv lines are "marker,vcpu,counters...": each marker snapshots the
counters of the thread that hit it (e7insn_mt.c). Markers:
  0 frame (swap, main thread)
  1 gui begin  2 Fast3D run begin  3 run end  4 gui end      (main thread)
  5/6 audio synthesis (alAudioFrame) begin/end              (audio thread)
  7/8 step_game_loop begin/end                               (game thread)
  9/10 display-list build (gfx_task_background + gfx_draw_frame) (game thread)
  99 per-thread totals at exit
Sections per presented frame (everything that ended since the previous swap):
  game    game logic: scripts, NPCs, collision, animation
  dlist   building the N64 display lists
  imgui   ImGui NewFrame/menus (Gui::StartDraw)
  fast3d  Fast3D interpreter: CPU T&L, combiner, VBO fill (GL is stubbed)
  imgui2  game view + ImGui render (Gui::EndDraw)
  audio   N64 audio synthesis
  main    the rest of the main thread: RCP service, swap, interpolation setup
The headless VI paces one game step per presented frame, as at 30 fps.
Cycle model: the sm64/c1 one (ARM1136JF-S + VFP11 at 680 MHz, low/high).
GPU time is not modelled here: frames.csv gives draws/triangles/upload bytes.
"""
import csv, os, statistics, sys

MHZ = 680
COST = {
    "alu": (1.0, 1.0), "mul": (2.0, 3.0), "load": (1.0, 2.0), "store": (1.0, 1.0),
    "ldm": (1.0, 1.0), "stm": (1.0, 1.0), "ldstm_regs": (0.5, 0.5), "branch": (1.3, 2.5),
    "varith": (1.5, 4.0), "vdiv": (15.0, 19.0), "vldst": (1.0, 2.0), "vmov": (2.0, 4.0),
    "imiss": (40.0, 80.0), "dmiss": (40.0, 80.0),
}
SECTIONS = ["game", "dlist", "imgui", "fast3d", "imgui2", "audio", "main"]
PAIRS = {2: ("imgui", 1), 3: ("fast3d", 2), 4: ("imgui2", 3), 6: ("audio", 5), 8: ("game", 7), 10: ("dlist", 9)}
MODES = ["startup", "logos", "title", "enter demo", "enter world", "WORLD", "change map", "game over",
         "BATTLE", "end battle", "pause", "unpause", "file select", "end file select", "intro", "demo"]


def zero(keys):
    return {k: 0 for k in keys}


def diff(a, b):
    return {k: b[k] - a[k] for k in a}


def acc(a, b):
    for k in b:
        a[k] += b[k]


def cyc(d, w):
    return sum(d.get(k, 0) * COST[k][w] for k in COST)


def ms(c):
    return c / (MHZ * 1000.0)


def pct(xs, p):
    xs = sorted(xs)
    return xs[min(len(xs) - 1, int(round(p / 100.0 * (len(xs) - 1))))] if xs else 0


def load(d):
    rows, totals = [], {}
    with open(os.path.join(d, "insn.csv")) as f:
        r = csv.reader(f)
        hdr = next(r)[2:]
        for row in r:
            if len(row) != len(hdr) + 2 or not all(x.isdigit() for x in row):
                continue   # a run still going: the last line may be cut off
            m, v = int(row[0]), int(row[1])
            c = dict(zip(hdr, map(int, row[2:])))
            if m == 99:
                totals[v] = c
            else:
                rows.append((m, v, c))
    return hdr, rows, totals


def frames_from(hdr, rows):
    """one dict of section counters per interval between frame markers"""
    open_ = {}           # (vcpu, begin id) -> snapshot
    cur = None           # sections of the frame being built
    main_vcpu, last_main = None, None
    out = []
    for m, v, c in rows:
        if m == 0:
            if cur is not None:
                tot = diff(last_main, c)
                inside = zero(hdr)
                for s in ("imgui", "fast3d", "imgui2"):
                    acc(inside, cur[s])
                cur["main"] = {k: tot[k] - inside[k] for k in hdr}
                out.append(cur)
            cur = {s: zero(hdr) for s in SECTIONS}
            main_vcpu, last_main = v, c
        elif m in (1, 5, 7, 9):
            open_[(v, m)] = c
        elif m in PAIRS:
            name, b = PAIRS[m]
            start = open_.pop((v, b), None)
            if start is not None and cur is not None:
                acc(cur[name], diff(start, c))
            if m in (2, 3):   # also the start of the next main-thread section
                open_[(v, m)] = c
    return out


def main(d, by_map):
    hdr, rows, totals = load(d)
    frames = frames_from(hdr, rows)
    meta = list(csv.DictReader(open(os.path.join(d, "frames.csv"))))
    # interval k (swap k -> swap k+1) is the work for frames.csv row k+1
    groups = {}
    for k, f in enumerate(frames):
        if k + 1 >= len(meta) or k < 5:
            continue
        m = meta[k + 1]
        mode = int(m["mode"])
        name = MODES[mode] if 0 <= mode < len(MODES) else str(mode)
        if by_map and name in ("WORLD", "BATTLE"):
            name += f" a{m['area']} m{m['map']}"
        groups.setdefault(name, []).append((f, m))

    print(f"{d}: {sum(len(v) for v in groups.values())} frames, ARM11 {MHZ} MHz; budget 33.3 ms = 30 fps\n")
    print("CPU ms per frame, median of low..high cost model [p95 high]")
    print(f"{'state':22} {'n':>5} |" + "".join(f" {s:>11} |" for s in SECTIONS) + f" {'TOTAL':>18} | Minsn")
    order = sorted(groups.items(), key=lambda kv: -len(kv[1]))
    for st, fl in order:
        if len(fl) < 15:
            continue
        row = f"{st:22} {len(fl):5} |"
        for s in SECTIONS:
            lo = statistics.median(ms(cyc(f[s], 0)) for f, _ in fl)
            hi = statistics.median(ms(cyc(f[s], 1)) for f, _ in fl)
            row += f" {lo:4.1f}..{hi:<5.1f}|"
        tlo = [sum(ms(cyc(f[s], 0)) for s in SECTIONS) for f, _ in fl]
        thi = [sum(ms(cyc(f[s], 1)) for s in SECTIONS) for f, _ in fl]
        ins = statistics.median(sum(f[s]["insn"] for s in SECTIONS) for f, _ in fl) / 1e6
        row += f" {statistics.median(tlo):5.1f}..{statistics.median(thi):<5.1f}[{pct(thi, 95):5.1f}] | {ins:5.1f}"
        print(row)

    play = [x for k, v in groups.items() if k.startswith(("WORLD", "BATTLE")) for x in v]
    if play:
        per = {s: zero(hdr) for s in SECTIONS}
        for f, _ in play:
            for s in SECTIONS:
                acc(per[s], f[s])
        allhi = sum(cyc(per[s], 1) for s in SECTIONS)
        print(f"\nWorld + battle frames ({len(play)}): share of CPU (high model), per-frame instructions, cache misses")
        for s in SECTIONS:
            t = per[s]
            hi = cyc(t, 1)
            miss = (t["imiss"] + t["dmiss"]) * COST["imiss"][1]
            print(f"  {s:7} {100 * hi / max(1, allhi):5.1f}%  {ms(hi) / len(play):5.1f} ms  "
                  f"{t['insn'] / len(play) / 1e6:6.2f} Minsn  "
                  f"I-miss/1k {1000 * t['imiss'] / max(1, t['insn']):5.1f}  "
                  f"D-miss {100 * t['dmiss'] / max(1, t['daccess']):4.1f}%  miss cycles {100 * miss / max(1, hi):4.1f}%  "
                  f"VFP {100 * (t['varith'] + t['vdiv'] + t['vldst'] + t['vmov']) / max(1, t['insn']):4.1f}%")

    if totals:
        print("\nWhole run, per thread (instructions; the boot's asset loading is on the main thread)")
        tsum = sum(t["insn"] for t in totals.values())
        for v, t in sorted(totals.items(), key=lambda kv: -kv[1]["insn"]):
            if t["insn"] < tsum * 0.005:
                continue
            print(f"  vcpu {v:2}  {t['insn'] / 1e9:7.2f} Ginsn  {100 * t['insn'] / tsum:5.1f}%")

    print("\nGL work per frame, median [p95]")
    cols = ["draws", "tris", "vbo_bytes", "programs", "tex_binds", "uniforms", "tex_uploads", "tex_upload_bytes",
            "gl_calls", "heap_bytes"]
    print(f"{'state':22} |" + "".join(f" {c[:12]:>14} |" for c in cols))
    for st, fl in order:
        if len(fl) < 15:
            continue
        row = f"{st:22} |"
        for c in cols:
            v = [float(m[c]) for _, m in fl]
            sc = 1024.0 if c.endswith("bytes") else 1.0
            sc = 1048576.0 if c == "heap_bytes" else sc
            row += f" {statistics.median(v) / sc:7.0f} [{pct(v, 95) / sc:4.0f}] |"
        print(row)
    print("(vbo/upload in KB, heap in MB)")


if __name__ == "__main__":
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    main(args[0] if args else "/work/build/pbprof/run-demo", "--by-map" in sys.argv)
