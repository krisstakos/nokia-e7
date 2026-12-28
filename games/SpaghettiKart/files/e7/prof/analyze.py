#!/usr/bin/env python3
"""
SpaghettiKart E7 frame-time estimate from build/skprof/{insn,frames}.csv.

  python3 analyze.py build/skprof

Markers (cumulative counters snapshotted by the qemu plugin):
  0 frame start (push_frame)   1 gui begin   2 Fast3D run begin   3 run end
  4 gui end                    5 audio begin 6 audio end
Sections per frame:
  game    0->1  game logic + display-list build + input
  imgui   1->2  ImGui NewFrame + menus/dock (Gui::StartDraw)
  fast3d  2->3  Fast3D interpreter: CPU T&L, combiner, VBO fill (GL calls are stubs)
  imgui2  3->4  game view + ImGui render (Gui::EndDraw)
  audio   5->6  N64 audio synthesis + HMAS music mix
  other   4->5 + 6->next 0   swap, frame pacing bookkeeping
Cycle model: the sm64/c1 one (ARM1136JF-S + VFP11 at 680 MHz, low/high).
GPU time is not modelled: frames.csv gives draws/triangles/upload bytes.
"""
import csv, os, statistics, sys

MHZ = 680
COST = {
    "alu": (1.0, 1.0), "mul": (2.0, 3.0), "load": (1.0, 2.0), "store": (1.0, 1.0),
    "ldm": (1.0, 1.0), "stm": (1.0, 1.0), "ldstm_regs": (0.5, 0.5), "branch": (1.3, 2.5),
    "varith": (1.5, 4.0), "vdiv": (15.0, 19.0), "vldst": (1.0, 2.0), "vmov": (2.0, 4.0),
    "imiss": (40.0, 80.0), "dmiss": (40.0, 80.0),
}
SECTIONS = ["game", "imgui", "fast3d", "imgui2", "audio", "other"]
STATES = {0: "title/start menu", 1: "main menu", 2: "player select", 3: "course select",
          4: "RACE", 5: "ending", 9: "credits", 65535: "boot"}


def load_markers(path):
    with open(path) as f:
        r = csv.reader(f)
        hdr = next(r)
        return [(int(row[0]), dict(zip(hdr[1:], map(int, row[1:])))) for row in r]


def diff(a, b):
    return {k: b[k] - a[k] for k in a}


def add(a, b):
    return {k: a[k] + b[k] for k in a}


def frames_from(rows):
    out = []
    i = 0
    while i < len(rows) and rows[i][0] != 0:
        i += 1
    while i + 7 < len(rows):
        ids = [rows[i + k][0] for k in range(8)]
        if ids != [0, 1, 2, 3, 4, 5, 6, 0]:
            i += 1
            while i < len(rows) and rows[i][0] != 0:
                i += 1
            out.append(None)  # keep alignment with frames.csv
            continue
        c = [rows[i + k][1] for k in range(8)]
        out.append({"game": diff(c[0], c[1]), "imgui": diff(c[1], c[2]), "fast3d": diff(c[2], c[3]),
                    "imgui2": diff(c[3], c[4]), "audio": diff(c[5], c[6]),
                    "other": add(diff(c[4], c[5]), diff(c[6], c[7]))})
        i += 7
    return out


def cyc(d, w):
    return sum(d.get(k, 0) * COST[k][w] for k in COST)


def ms(c):
    return c / (MHZ * 1000.0)


def pct(xs, p):
    xs = sorted(xs)
    return xs[min(len(xs) - 1, int(round(p / 100.0 * (len(xs) - 1))))]


def main(d):
    frames = frames_from(load_markers(os.path.join(d, "insn.csv")))
    meta = list(csv.DictReader(open(os.path.join(d, "frames.csv"))))
    # frames.csv row 0 is the frame drawn before the first push_frame
    groups = {}
    for k, f in enumerate(frames):
        if f is None or k + 1 >= len(meta):
            continue
        m = meta[k + 1]
        st = int(m["gamestate"])
        if st == 4:   # races: by screen mode (one player / split screen)
            st = ("RACE 1P", "RACE 2P vert", "RACE 2P horiz", "RACE 3P/4P")[min(3, int(m.get("screen_mode", 0)))]
        groups.setdefault(st, []).append((f, m))

    print(f"{sum(len(v) for v in groups.values())} frames, ARM11 {MHZ} MHz; budget 33.3 ms = 30 fps\n")
    print("CPU ms per frame, median of low..high cost model [p95 high]")
    hdr = f"{'state':17} {'n':>5} |" + "".join(f" {s:>11} |" for s in SECTIONS) + f" {'TOTAL':>18} | Minsn"
    print(hdr)
    for st, fl in sorted(groups.items(), key=lambda kv: -len(kv[1])):
        if len(fl) < 20:
            continue
        row = f"{STATES.get(st, st)!s:17} {len(fl):5} |"
        for s in SECTIONS:
            lo = statistics.median(ms(cyc(f[s], 0)) for f, _ in fl)
            hi = statistics.median(ms(cyc(f[s], 1)) for f, _ in fl)
            row += f" {lo:4.1f}..{hi:<5.1f}|"
        tlo = [sum(ms(cyc(f[s], 0)) for s in SECTIONS) for f, _ in fl]
        thi = [sum(ms(cyc(f[s], 1)) for s in SECTIONS) for f, _ in fl]
        ins = statistics.median(sum(f[s]["insn"] for s in SECTIONS) for f, _ in fl) / 1e6
        row += f" {statistics.median(tlo):5.1f}..{statistics.median(thi):<5.1f}[{pct(thi, 95):5.1f}] | {ins:5.1f}"
        print(row)

    race = groups.get("RACE 1P", [])
    if race:
        tot = {k: 0 for k in race[0][0]["game"]}
        per = {s: dict(tot) for s in SECTIONS}
        for f, _ in race:
            for s in SECTIONS:
                for k, v in f[s].items():
                    per[s][k] += v
                    tot[k] += v
        allhi = sum(cyc(per[s], 1) for s in SECTIONS)
        print("\nOne-player race: share of CPU (high model), instructions/frame, cache-miss share of that section")
        for s in SECTIONS:
            t = per[s]
            hi = cyc(t, 1)
            miss = (t["imiss"] + t["dmiss"]) * COST["imiss"][1]
            print(f"  {s:7} {100 * hi / allhi:5.1f}%  {t['insn'] / len(race) / 1e6:6.2f} Minsn  "
                  f"I-miss/1k {1000 * t['imiss'] / max(1, t['insn']):5.1f}  "
                  f"D-miss {100 * t['dmiss'] / max(1, t['daccess']):4.1f}%  miss cycles {100 * miss / max(1, hi):4.1f}%  "
                  f"VFP {100 * (t['varith'] + t['vdiv'] + t['vldst'] + t['vmov']) / max(1, t['insn']):4.1f}%")

    print("\nGL work per frame, median [p95]")
    cols = ["draws", "tris", "vbo_bytes", "programs", "tex_binds", "uniforms", "tex_uploads", "tex_upload_bytes",
            "fb_copies", "heap_bytes"]
    print(f"{'state':17} |" + "".join(f" {c[:12]:>14} |" for c in cols))
    for st, fl in sorted(groups.items(), key=lambda kv: -len(kv[1])):
        if len(fl) < 20:
            continue
        row = f"{STATES.get(st, st)!s:17} |"
        for c in cols:
            v = [float(m[c]) for _, m in fl]
            sc = 1024.0 if c.endswith("bytes") else 1.0
            sc = 1048576.0 if c == "heap_bytes" else sc
            row += f" {statistics.median(v) / sc:7.0f} [{pct(v, 95) / sc:4.0f}] |"
        print(row)
    print("(vbo/upload in KB, heap in MB)")


if __name__ == "__main__":
    main(sys.argv[1] if len(sys.argv) > 1 else "/work/build/skprof")
