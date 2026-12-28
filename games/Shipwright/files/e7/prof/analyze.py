#!/usr/bin/env python3
"""
Ship of Harkinian E7 frame-time estimate from a run dir with insn.csv + frames.csv.

  python3 analyze.py build/swprof/run-demo [--by-scene] [--fps 20]

PaperBoat's analyzer (sources/PaperBoat/e7/prof/analyze.py: same plugin, cycle
model and markers), except that SoH runs game logic, display-list build and
rendering all on the main thread; only audio synthesis has its own (the main
thread waits for it each frame, so on the single-core E7 it adds up).
Markers:
  0 frame (swap)   1 gui begin  2 Fast3D run begin  3 run end  4 gui end
  5/6 audio synthesis (audio thread)
  7/8 Play_Update   9/10 Play_Draw  (src/code/z_play.c)
Sections per presented frame:
  game    Play_Update: actors, collision, camera, cutscenes
  dlist   Play_Draw: building the N64 display lists
  imgui   ImGui NewFrame (Gui::StartDraw)
  fast3d  Fast3D interpreter: CPU T&L, combiner, VBO fill (GL is stubbed)
  imgui2  game view + ImGui render (Gui::EndDraw)
  audio   N64 audio synthesis
  main    the rest of the main thread: Graph_Update, interpolation, swap
"""
import os, statistics, sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../../PaperBoat/e7/prof"))
from analyze import COST, MHZ, acc, cyc, diff, load, ms, pct, zero  # noqa: E402
import csv  # noqa: E402

SECTIONS = ["game", "dlist", "imgui", "fast3d", "imgui2", "audio", "main"]
MAIN_SECTIONS = ["game", "dlist", "imgui", "fast3d", "imgui2"]
PAIRS = {2: ("imgui", 1), 3: ("fast3d", 2), 4: ("imgui2", 3), 6: ("audio", 5), 8: ("game", 7), 10: ("dlist", 9)}
MODES = ["menus", "title demo", "PLAY"]


def frames_from(hdr, rows):
    open_, cur, last_main, out = {}, None, None, []
    for m, v, c in rows:
        if m == 0:
            if cur is not None:
                tot = diff(last_main, c)
                inside = zero(hdr)
                for s in MAIN_SECTIONS:
                    acc(inside, cur[s])
                cur["main"] = {k: tot[k] - inside[k] for k in hdr}
                out.append(cur)
            cur = {s: zero(hdr) for s in SECTIONS}
            last_main = c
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


def main(d, by_scene, fps):
    hdr, rows, totals = load(d)
    frames = frames_from(hdr, rows)
    meta = list(csv.DictReader(open(os.path.join(d, "frames.csv"))))
    groups = {}
    for k, f in enumerate(frames):
        if k + 1 >= len(meta) or k < 5:
            continue
        m = meta[k + 1]
        mode = int(m["mode"])
        name = MODES[mode] if 0 <= mode < len(MODES) else str(mode)
        if by_scene and mode:
            name += f" s{m['scene']} r{m['room']}"
        groups.setdefault(name, []).append((f, m))

    budget = 1000.0 / fps
    print(f"{d}: {sum(len(v) for v in groups.values())} frames, ARM11 {MHZ} MHz; "
          f"budget {budget:.1f} ms = {fps} fps\n")
    print("CPU ms per presented frame, median of low..high cost model [p95 high]")
    print(f"{'state':22} {'n':>5} |" + "".join(f" {s:>11} |" for s in SECTIONS) + f" {'TOTAL':>18} | Minsn")
    order = sorted(groups.items(), key=lambda kv: -len(kv[1]))
    for st, fl in order:
        if len(fl) < 10:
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

    play = [x for k, v in groups.items() if not k.startswith("menus") for x in v]
    if play:
        per = {s: zero(hdr) for s in SECTIONS}
        for f, _ in play:
            for s in SECTIONS:
                acc(per[s], f[s])
        allhi = sum(cyc(per[s], 1) for s in SECTIONS)
        lo = statistics.median(sum(ms(cyc(f[s], 0)) for s in SECTIONS) for f, _ in play)
        hi = statistics.median(sum(ms(cyc(f[s], 1)) for s in SECTIONS) for f, _ in play)
        print(f"\nPlay frames ({len(play)}): median {lo:.1f}..{hi:.1f} ms -> about "
              f"{min(fps, 1000 / hi):.0f}..{min(fps, 1000 / lo):.0f} fps (CPU only)")
        print("Share of CPU (high model), per-frame instructions, cache misses")
        for s in SECTIONS:
            t = per[s]
            h = cyc(t, 1)
            miss = (t["imiss"] + t["dmiss"]) * COST["imiss"][1]
            print(f"  {s:7} {100 * h / max(1, allhi):5.1f}%  {ms(h) / len(play):5.1f} ms  "
                  f"{t['insn'] / len(play) / 1e6:6.2f} Minsn  "
                  f"I-miss/1k {1000 * t['imiss'] / max(1, t['insn']):5.1f}  "
                  f"D-miss {100 * t['dmiss'] / max(1, t['daccess']):4.1f}%  miss cycles {100 * miss / max(1, h):4.1f}%  "
                  f"VFP {100 * (t['varith'] + t['vdiv'] + t['vldst'] + t['vmov']) / max(1, t['insn']):4.1f}%")

    if totals:
        print("\nWhole run, per thread (instructions; boot's asset loading is on the main thread)")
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
        if len(fl) < 10:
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
    fps = 20
    if "--fps" in sys.argv:
        fps = int(sys.argv[sys.argv.index("--fps") + 1])
        args = [a for a in args if a != str(fps)]
    main(args[0] if args else "/work/build/swprof/run-demo", "--by-scene" in sys.argv, fps)
