#!/usr/bin/env python3
"""E7 estimate for Tarzan from prof/run.sh:  analyze.py build/tarzan/prof/TAG [first] [last]

Counts (qemu-arm + e7insn) -> ms at 680 MHz with the cycle costs of the other ports' profilers, plus what a
real E7 measured in December 2026:
  - GoldenEye's December build in this same model: 14.7 (low costs) .. 26.2 ms (high) a frame for 69 draws and
    901 triangles, without the GL driver. The phone's logs of 4.7.20 (Dam, 44 windows of 120 frames), fitted to
    draws and triangles, give about 18 ms for such a scene WITH the driver. The low costs match best; the
    middle, used here, errs on the slow side.
  - Drawing calls: Bounce 1.0.1 (one buffer a picture, as here): 2.5 ms for 45 draws; GoldenEye's sampler:
    45% of its drawing thread's CPU was in the driver, about 8 ms for 125 draws. -> 0.06 ms a draw.
  - In busy frames the clock ran 1/0.70 times as long as the game's own CPU time (GoldenEye, 4 logs): the
    system, the window server and waiting for the GPU take the rest.
"worst" is a second, independent guess: GoldenEye's measured wall time for drawing, 3.5 + 0.144 ms a draw +
7.15 ms per 1000 triangles, whose renderer does far more work per triangle than ours.
"""
import csv, os, sys, bisect, collections
COST = {"alu": (1, 1), "mul": (2, 3), "load": (1, 2), "store": (1, 1), "ldm": (1, 1), "stm": (1, 1), "ldstm_regs": (.5, .5), "branch": (1.3, 2.5),
        "varith": (1.5, 4), "vdiv": (15, 19), "vldst": (1, 2), "vmov": (2, 4), "imiss": (40, 80), "dmiss": (40, 80)}
DRAW_MS, SHARE, MHZ = 0.06, 0.70, 680
d = sys.argv[1]; first = int(sys.argv[2]) if len(sys.argv) > 2 else 0; last = int(sys.argv[3]) if len(sys.argv) > 3 else 10**9
def ms(a, b): return sum((b[k] - a[k]) * (COST[k][0] + COST[k][1]) / 2 for k in COST) / (MHZ * 1e3)
fr = list(csv.DictReader(open(d + '/frames.csv'))); out = []; prev = None; gfx = None; gms = 0; n = 0; aud = 0
for r in csv.DictReader(open(d + '/insn.csv')):
    m = int(r['marker']); c = {k: int(v) for k, v in r.items() if k != 'marker'}
    if m == 1: gfx = c
    elif m == 2 and gfx: gend = c
    elif m == 3: aud += 1
    elif m == 0:
        if prev and n < len(fr):
            f = {k: int(v) for k, v in fr[n].items()}
            tot = ms(prev, c); g = ms(gfx, gend) if gfx else 0; drv = f['draws'] * DRAW_MS
            out.append(dict(n=n + 1, cpu=tot, gfx=g, drv=drv, wall=(tot + drv) / SHARE, worst=3.5 + .144 * f['draws'] + 7.15 * f['tris'] / 1e3 + (tot - g) / SHARE, insn=(c['insn'] - prev['insn']) / 1e6, aud=aud, **f))
        prev = c; n += 1; aud = 0; gfx = None
out = [o for o in out if first <= o['n'] <= last]
def show(t, q):
    if not q: return
    a = lambda k: sum(o[k] for o in q) / len(q)
    w = sorted(o['wall'] for o in q); p = lambda x: w[min(len(w) - 1, int(x * len(w)))]
    fps = sum(1 for _ in q) * 1000 / sum(max(33.4, o['wall']) for o in q)
    print(f"{t:22} {len(q):5} frames  game+audio {a('cpu') - a('gfx'):5.1f}  renderer {a('gfx'):5.1f}  GL driver {a('drv'):4.1f} ms | phone time mean {a('wall'):5.1f} p50 {p(.5):5.1f} p95 {p(.95):5.1f}, worst-case mean {a('worst'):4.1f} ms -> about {fps:4.1f} fps (30 = cap)"
          f" | draws {a('draws'):4.0f} tris {a('tris'):5.0f} verts {a('verts'):5.0f} tex/frame {a('tex'):4.1f} ({a('tbytes')/1024:4.0f} KB) Minsn {a('insn'):4.1f}")
show('all', out); show('menus (no 3D)', [o for o in out if o['verts'] == 0]); show('3D', [o for o in out if o['verts'] > 0])
q = [o for o in out if o['verts'] > 300]
for i in range(0, len(q), 150): show(f"  3D from frame {q[i]['n']}", q[i:i + 150])
if os.path.exists(d + '/hot.csv'):
    ad, nm = [], []
    for l in open(d + '/syms.txt'):
        x = l.split()
        if len(x) == 3 and x[1] in 'tTwW' and not x[2].startswith('$'): ad.append(int(x[0], 16)); nm.append(x[2])
    fn = collections.defaultdict(lambda: [0, 0, 0])
    for l in open(d + '/hot.csv'):
        va, k, ex, im, dm = l.split(','); f = fn[nm[max(0, bisect.bisect_right(ad, int(va, 16)) - 1)]]; f[0] += int(k) * int(ex); f[1] += int(im); f[2] += int(dm)
    nf = len([o for o in out if o['n'] >= int(os.environ.get('FROM', 0))]); cy = {k: (v[0] * 1.5 + (v[1] + v[2]) * 60) / (MHZ * 1e3) / nf for k, v in fn.items()}; T = sum(cy.values())
    print(f"\nhot functions over {nf} frames, {T:.1f} ms a frame")
    for k, v in sorted(cy.items(), key=lambda x: -x[1])[:int(os.environ.get('TOP', 30))]: print(f"{v:6.2f} ms {100 * v / T:5.1f}%  {fn[k][0] / 1e6 / nf:6.3f} Minsn  miss {100 * (fn[k][1] + fn[k][2]) * 60 / max(1, v * MHZ * 1e3 * nf):3.0f}%  {k}")
