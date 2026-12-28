#!/usr/bin/env python3
"""
Half-Life E7 frame-time estimate from a run dir with insn.csv + frames.csv
(prof/run.sh).

  python3 analyze.py build/hlprof/run-<tag>

Markers (prof_host.c), all on the one engine thread:
  0 frame end   1/2 server   3/4 world   5/6 post   7/8 sound   9/10 present
Sections per frame:
  server   game logic: monsters, physics, triggers (Host_ServerFrame + hl.dll)
  world    3D view: ref_soft BSP, sky, studio models, sprites, particles (V_RenderView)
  2D       HUD, touch overlay, console, menu (V_PostRender without present)
  present  copying the 640x360 RGB565 frame into the GL texture (glTexSubImage2D's copy)
  sound    mixing channels into the DMA ring (SND_UpdateSound)
  client   the rest: client.dll frame, packets, prediction, entity setup
The clock is virtual: every frame is one frame of a phone holding 30 fps.
Cycle model: the sm64/c1/PaperBoat one (ARM1136JF-S + VFP11 at 680 MHz;
low..high cost per instruction class, 40..80 cycles per L1 miss).
GPU (ref_gl / gles3compat runs, frames.csv has GL counters): the CPU side of
the driver is added as a range, DRV_DRAW us per draw call + DRV_CALL us per
other GL call + texture/buffer bytes copied at DRV_MBS MB/s (a VideoCore-class
ES 2.0 driver on an ARM11). GPU fill time is not modelled; it overlaps the CPU.
"""
import csv, os, statistics, sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../../../sources/PaperBoat/e7/prof"))
from analyze import COST, MHZ, cyc, ms, pct, zero, diff, acc  # noqa: E402  (shared cost model)

DRV_DRAW = (8.0, 25.0)   # us per glDraw* (state validation, attribute copy)
DRV_CALL = (0.3, 1.0)    # us per other GL call
DRV_MBS = (200.0, 100.0)  # MB/s for glTex*/glBuffer* copies

SECTIONS = ["server", "world", "2D", "present", "sound", "client"]
PAIRS = {2: ("server", 1), 4: ("world", 3), 6: ("post", 5), 8: ("sound", 7), 10: ("present", 9)}


def load(d):
    rows = []
    with open(os.path.join(d, "insn.csv")) as f:
        r = csv.reader(f)
        hdr = next(r)[2:]
        for row in r:
            if len(row) != len(hdr) + 2 or not all(x.isdigit() for x in row):
                continue
            m = int(row[0])
            if m != 99:
                rows.append((m, dict(zip(hdr, map(int, row[2:])))))
    return hdr, rows


def frames_from(hdr, rows):
    out, open_, last = [], {}, None
    cur = {s: zero(hdr) for s in ("server", "world", "post", "sound", "present")}
    for m, c in rows:
        if m == 0:
            if last is not None:
                tot = diff(last, c)
                f = {"server": cur["server"], "world": cur["world"], "sound": cur["sound"],
                     "present": cur["present"], "2D": diff(cur["present"], cur["post"])}
                inside = zero(hdr)
                for s in ("server", "world", "post", "sound"):
                    acc(inside, cur[s])
                f["client"] = diff(inside, tot)
                out.append(f)
            else:
                out.append(None)  # everything up to the first frame: init
            last = c
            cur = {s: zero(hdr) for s in ("server", "world", "post", "sound", "present")}
        elif m in (1, 3, 5, 7, 9):
            open_[m] = c
        elif m in PAIRS:
            name, b = PAIRS[m]
            if b in open_:
                acc(cur[name], diff(open_.pop(b), c))
    return out


def main(d):
    hdr, rows = load(d)
    frames = frames_from(hdr, rows)
    meta = list(csv.DictReader(open(os.path.join(d, "frames.csv"))))
    groups = {}
    skip = {}
    for k, f in enumerate(frames):
        if f is None or k >= len(meta):
            continue
        m = meta[k]
        state = {"0": "loading", "1": "", "2": "menu"}[m["state"]]
        if state == "loading":
            continue
        name = m["map"] if not state else state
        # the first frames after a load warm caches and spawn the level: report them apart
        skip[name] = skip.get(name, 0) + 1
        if skip[name] <= 10 and name != "menu":
            continue
        if "draws" in m:
            calls, draws = int(m["glcalls"]), int(m["draws"])
            nbytes = int(m["texbytes"]) + int(m["bufbytes"])
            f["gl"] = {"draws": draws, "calls": calls, "verts": int(m["verts"]),
                       "ms": tuple((draws * DRV_DRAW[i] + (calls - draws) * DRV_CALL[i]) / 1000
                                   + nbytes / (DRV_MBS[i] * 1e3) for i in (0, 1))}
        groups.setdefault(name, []).append(f)

    gl = any("gl" in fl[0] for fl in groups.values())
    print(f"{d}: ARM11 {MHZ} MHz, 640x360 {'ref_gl on ES 2.0 (+driver estimate)' if gl else 'ref_soft'}; budget 33.3 ms = 30 fps, 50 ms = 20 fps\n")
    print("CPU ms per frame, median of the low..high cost model; TOTAL also gives p95 (high)")
    print(f"{'map':10} {'n':>4} |" + "".join(f" {s:>11} |" for s in SECTIONS) + f" {'TOTAL':>18} | Minsn |  fps (lo..hi)")
    level = []
    for name, fl in groups.items():
        row = f"{name:10} {len(fl):4} |"
        for s in SECTIONS:
            lo = statistics.median(ms(cyc(f[s], 0)) for f in fl)
            hi = statistics.median(ms(cyc(f[s], 1)) for f in fl)
            row += f" {lo:4.1f}..{hi:<5.1f}|"
        tlo = [sum(ms(cyc(f[s], 0)) for s in SECTIONS) for f in fl]
        thi = [sum(ms(cyc(f[s], 1)) for s in SECTIONS) for f in fl]
        ins = statistics.median(sum(f[s]["insn"] for s in SECTIONS) for f in fl) / 1e6
        if "gl" in fl[0]:
            tlo = [t + f["gl"]["ms"][0] for t, f in zip(tlo, fl)]
            thi = [t + f["gl"]["ms"][1] for t, f in zip(thi, fl)]
        mlo, mhi = statistics.median(tlo), statistics.median(thi)
        row += f" {mlo:5.1f}..{mhi:<5.1f}[{pct(thi, 95):5.1f}] | {ins:5.1f} | {1000 / mhi:4.1f}..{1000 / mlo:4.1f}"
        print(row)
        if "gl" in fl[0]:
            g = lambda k: statistics.median(f["gl"][k] for f in fl)
            glo = statistics.median(f["gl"]["ms"][0] for f in fl)
            ghi = statistics.median(f["gl"]["ms"][1] for f in fl)
            print(f"{'':10}      GL: {g('draws'):.0f} draws, {g('calls'):.0f} calls, {g('verts'):.0f} verts"
                  f" -> driver {glo:.1f}..{ghi:.1f} ms (in TOTAL)")
        if name != "menu":
            level += fl

    if level:
        per = {s: zero(hdr) for s in SECTIONS}
        for f in level:
            for s in SECTIONS:
                acc(per[s], f[s])
        allhi = sum(cyc(per[s], 1) for s in SECTIONS)
        print(f"\nAll level frames ({len(level)}): share of CPU (high model), per frame")
        for s in SECTIONS:
            t = per[s]
            hi = cyc(t, 1)
            miss = (t["imiss"] + t["dmiss"]) * COST["imiss"][1]
            print(f"  {s:8} {100 * hi / max(1, allhi):5.1f}%  {ms(hi) / len(level):5.1f} ms  "
                  f"{t['insn'] / len(level) / 1e6:6.2f} Minsn  "
                  f"I-miss/1k {1000 * t['imiss'] / max(1, t['insn']):5.1f}  "
                  f"D-miss {100 * t['dmiss'] / max(1, t['daccess']):4.1f}%  miss cycles {100 * miss / max(1, hi):4.1f}%  "
                  f"VFP {100 * (t['varith'] + t['vdiv'] + t['vldst'] + t['vmov']) / max(1, t['insn']):4.1f}%")


if __name__ == "__main__":
    main(sys.argv[1] if len(sys.argv) > 1 else "build/hlprof/run")
