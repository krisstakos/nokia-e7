#!/usr/bin/env python3
"""
GPU-side workload of a SKPROF_GPU=1 run and a rough Nokia E7 GPU time range.

  python3 gpu.py build/skprof/run-g1 [build/skprof/run-g2 ...]

The profile's GL stubs clip every triangle like the GPU and count the pixels
it covers in the viewport (frags: no depth rejection, no scissor), the blended
ones, and fragments x texture samples of the bound shader. The Qt frontend's
own passes (FXAA, touch buttons) are not in the profile and are added from
their known size.

E7 GPU: Broadcom BCM2727 (VideoCore III), 640x360. Its fill rate is not
published (32 Mtri/s is the only vendor figure), so the cost model is a range:
  per fragment         3.3 .. 6.7 ns  (150 .. 300 Mpixel/s effective)
  per extra tex sample 1.5 .. 3.0 ns
  per triangle (setup) 100 .. 200 ns  (5 .. 10 Mtri/s achieved of 32 peak)
  per vertex           20 .. 40 ns
  texture upload       5 .. 10 ns/byte (CPU-side conversion + copy)
  per draw call        15 .. 50 us of driver work, on the ARM11 CPU
The on-device perf meter (menu: Perf meter) measures the real numbers.
"""
import csv, os, statistics, sys

FRAME_PX = 640 * 360
# FXAA (frontend default): copy of the frame into a texture + a full-screen
# pass with 5 texture reads per pixel
FXAA_FRAGS = 2 * FRAME_PX
FXAA_SAMPLES = FRAME_PX * (1 + 5)

LO = dict(frag=3.3e-9, samp=1.5e-9, tri=100e-9, vert=20e-9, upload=5e-9, draw=15e-6)
HI = dict(frag=6.7e-9, samp=3.0e-9, tri=200e-9, vert=40e-9, upload=10e-9, draw=50e-6)


def gpu_ms(r, c, fxaa):
    frags = r["frags"] + (FXAA_FRAGS if fxaa else 0)
    extra_samp = max(0.0, r["tex_samples"] - r["frags"]) + (FXAA_SAMPLES - FXAA_FRAGS if fxaa else 0)
    return 1e3 * (frags * c["frag"] + extra_samp * c["samp"] + r["tris"] * c["tri"] + r["verts"] * c["vert"])


def med(xs):
    return statistics.median(xs) if xs else 0


def p95(xs):
    xs = sorted(xs)
    return xs[min(len(xs) - 1, int(round(0.95 * (len(xs) - 1))))] if xs else 0


def label(m):
    if m["gamestate"] != "4":
        return None
    return ("RACE 1P", "RACE 2P", "RACE 2P", "RACE 3P/4P")[min(3, int(m["screen_mode"]))]


def main(dirs):
    print("GPU workload per race frame, median [p95]; frags = rasterised pixels (640x360 = 0.23 Mpx)\n")
    hdr = (f"{'run':10} {'state':10} {'n':>4} | {'draws':>9} | {'tris':>11} | {'Mfrags':>11} | {'overdraw':>8} |"
           f" {'blend%':>6} | {'tex/frag':>8} | {'upKB':>9} | {'GPU ms (no AA)':>15} | {'GPU ms (FXAA)':>14} | {'driver CPU ms':>13}")
    print(hdr)
    for d in dirs:
        rows = list(csv.DictReader(open(os.path.join(d, "frames.csv"))))
        if "frags" not in rows[0]:
            print(f"{d}: not a SKPROF_GPU=1 run")
            continue
        groups = {}
        for m in rows:
            st = label(m)
            if st:
                groups.setdefault(st, []).append({k: float(v) for k, v in m.items() if k not in ("p1x", "p1z")})
        for st, rs in sorted(groups.items()):
            if len(rs) < 20:
                continue
            col = lambda k: [r[k] for r in rs]
            g0 = [gpu_ms(r, LO, False) for r in rs]
            g1 = [gpu_ms(r, HI, False) for r in rs]
            f0 = [gpu_ms(r, LO, True) for r in rs]
            f1 = [gpu_ms(r, HI, True) for r in rs]
            u0 = [r["tex_upload_bytes"] * LO["upload"] * 1e3 + r["draws"] * LO["draw"] * 1e3 for r in rs]
            u1 = [r["tex_upload_bytes"] * HI["upload"] * 1e3 + r["draws"] * HI["draw"] * 1e3 for r in rs]
            fr = col("frags")
            bl = [100 * r["blend_frags"] / r["frags"] if r["frags"] else 0 for r in rs]
            ts = [r["tex_samples"] / r["frags"] if r["frags"] else 0 for r in rs]
            print(f"{os.path.basename(d):10} {st:10} {len(rs):4} | {med(col('draws')):4.0f} [{p95(col('draws')):3.0f}] |"
                  f" {med(col('tris')):5.0f} [{p95(col('tris')):4.0f}] | {med(fr) / 1e6:4.2f} [{p95(fr) / 1e6:4.2f}] |"
                  f" {med(fr) / FRAME_PX:7.1f}x | {med(bl):5.0f}% | {med(ts):8.2f} |"
                  f" {med(col('tex_upload_bytes')) / 1024:4.0f} [{p95(col('tex_upload_bytes')) / 1024:3.0f}] |"
                  f" {med(g0):5.1f}..{med(g1):<5.1f}[{p95(g1):4.1f}] | {med(f0):5.1f}..{med(f1):<5.1f}[{p95(f1):4.1f}]|"
                  f" {med(u0):5.1f}..{med(u1):<5.1f}")
    print("\nGPU ms: the GPU's own time per frame (runs in parallel with the CPU; the frame takes the larger of the two).")
    print("driver CPU ms: GL driver work per frame on the ARM11, on top of the CPU profile (draw calls + texture uploads).")
    print("Budget: 33.3 ms at 30 fps.")


if __name__ == "__main__":
    main(sys.argv[1:] or ["/work/build/skprof"])
