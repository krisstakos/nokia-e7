#!/usr/bin/env python3
"""The endless level: data/endless.hgr, data/endless_objectlibrary.hgr and
src/endless_track.h.

  tools/endless.py            (from the app's folder)

The level is a box of track pieces. Each is a section N_pNN of its own, made at
the origin and rolling off towards +x; src/endless.c puts them one behind the
other in random order while the ball rolls, and tells the game to link and unlink
them. The start (the tilting box, its camera, the timer, the sky) is Score Level
1's. The header has the middle line of every piece: how far the ball has come,
where the next piece goes and where to put a ball that fell."""
import math, os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hgr import Scene, Shape, Node, ntx_read

APP = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..')
W, S = 900.0, 0.18              # width and slope where pieces meet
ROAD, SIDE, PLAIN, BEAN, WOOD = 0, 1, 3, 6, 7     # Score Level 1's materials
LIB = 'endless_objectlibrary.hgr'
SWAP = ((1, 0, 0), (0, 0, -1), (0, 1, 0))       # the files have z down: every top node turns it upright
BACK = ((1, 0, 0), (0, 0, 1), (0, -1, 0))


def rot(yaw):
    c, s = math.cos(yaw), math.sin(yaw)
    return ((c, 0, -s), (0, 1, 0), (s, 0, c))
def mul(a, b): return tuple(tuple(sum(a[i][k] * b[k][j] for k in range(3)) for j in range(3)) for i in range(3))
def mat(r, p): return [r[0][0], r[0][1], r[0][2], p[0], r[1][0], r[1][1], r[1][2], p[1], r[2][0], r[2][1], r[2][2], p[2]]
def inside(r, p): return mat(mul(BACK, r), (p[0], p[2], -p[1]))      # a place in the world, seen from a top node
def ease(t): return t * t * (3 - 2 * t)


class Path:
    """segs: (length, turn in degrees, slope at its end, width at its end[, drop])"""
    STEP = 50
    def __init__(s, segs, slope=S, width=W):
        s.p = []; x = y = z = yaw = d = 0.0; s.cuts = [0.0]
        for seg in segs:
            ln, turn, sl1, w1 = seg[:4]; drop = seg[4] if len(seg) > 4 else 0
            n = max(1, round(ln / s.STEP)); h = ln / n; turn = math.radians(turn)
            y -= drop
            for i in range(n):
                t = (i + 0.5) / n
                bank = 0.26 * max(-1, min(1, turn * 1300 / ln)) * min(1, math.sin(math.pi * (i / n)) * 1.6)
                s.p.append((d, x, y, z, yaw, width + (w1 - width) * ease(i / n), bank))
                yaw += turn / n * 0.5
                sl = slope + (sl1 - slope) * ease(t)
                x += math.cos(yaw) * h; z += math.sin(yaw) * h; y -= sl * h; d += h
                yaw += turn / n * 0.5
            slope, width = sl1, w1; s.cuts.append(d)
        s.p.append((d, x, y, z, yaw, width, 0.0)); s.len = d
    def at(s, d):
        d = max(0, min(s.len, d)); lo, hi = 0, len(s.p) - 1
        while hi - lo > 1:
            m = (lo + hi) // 2
            if s.p[m][0] <= d: lo = m
            else: hi = m
        a, b = s.p[lo], s.p[hi]; t = (d - a[0]) / max(1e-6, b[0] - a[0])
        return [u + (v - u) * t for u, v in zip(a, b)]
    def point(s, d, side=0.0, up=0.0):
        _, x, y, z, yaw, w, bank = s.at(d)
        return (x - math.sin(yaw) * side, y + up + side * math.tan(bank), z + math.cos(yaw) * side)


# across: (part of the half width, sideways, up, texture place)
def road(lip=1.0):
    return [(-1, -110, 170 * lip, .02), (-1, 0, 25 * lip, .17), (-.55, 0, 0, .33), (.55, 0, 0, .67), (1, 0, 25 * lip, .83), (1, 110, 170 * lip, .98)]


def WALLS(d): return road(1.9)              # higher sides, for bends


def pipe(k):
    """a flat road that becomes a half pipe as k goes 0..1"""
    r = []
    for i, (e, side, up, u) in enumerate(road()):
        a = math.radians((-78, -48, -16, 16, 48, 78)[i]); R = 760
        r.append((e * (1 - k), side * (1 - k) + k * R * math.sin(a), up * (1 - k) + k * R * (1 - math.cos(a)), u))
    return r


class Piece:
    def __init__(s, name, segs, level=0, weight=10, pace=1, top=3400):
        """pace: 0 a rest, 1 fast, 2 needs care, 3 the cannon; top: how fast the ball may roll"""
        s.pace, s.top, s.deco, s.gad = pace, top, [], []
        s.name, s.level, s.weight, s.path, s.road, s.side, s.beans, s.objs, s.spin = name, level, weight, Path(segs), [], [], [], [], []
        s.gaps = []
    def ribbon(s, a, b, across=None, step=480, shift=None, skirt=True, tex=(0, 1)):
        """floor from a to b of the path; across(d) gives the profile, shift(d) moves it sideways and sets the width"""
        P = s.path; ds = [a]
        while ds[-1] < b - 1:       # shorter steps in bends and over crests
            d = ds[-1]; h = step
            while h > 130:
                A, B = P.at(d), P.at(min(b, d + h)); m = P.at(min(b, d + h / 2))
                if abs(B[4] - A[4]) < .3 and abs(m[2] - (A[2] + B[2]) / 2) < 14: break
                h *= .8
            ds.append(b if d + h > b - 90 else d + h)
        rows = []
        for d in ds:
            pr = across(d) if across else road(); half = P.at(d)[5] / 2; mid = 0
            if shift: mid, half = shift(d)
            rows.append((d, [P.point(d, mid + e * half + side, up) for e, side, up, u in pr], [q[3] for q in pr]))
        reps = max(1, round((b - a) / 1500)); pos, uv, tri = [], [], []
        n = len(rows[0][1])
        # at most seven turns of the picture in one mesh
        for d, row, us in rows:
            v = (d - a) / (b - a) * min(reps, 7)
            for p, u in zip(row, us): pos.append(p); uv.append((tex[0] + (tex[1] - tex[0]) * u, v))
        for i in range(len(rows) - 1):
            for k in range(n - 1):
                q = i * n + k; tri += [(q, q + 1, q + n), (q + 1, q + n + 1, q + n)]
        s.road.append((pos, uv, tri))
        if skirt:
            pos, uv, tri = [], [], []
            for d, row, us in rows:
                v = (d - a) / (b - a) * min(7, max(1, round((b - a) / 700)))
                for p in (row[0], row[-1]): pos += [p, (p[0], p[1] - 330, p[2])]; uv += [(v, .02), (v, .98)]
            for i in range(len(rows) - 1):
                q = i * 4; tri += [(q, q + 4, q + 1), (q + 1, q + 4, q + 5), (q + 2, q + 3, q + 6), (q + 3, q + 7, q + 6)]
            for r, f in ((0, 0), (len(rows) - 1, 1)):       # ends, seen across a gap or a step
                row = rows[r][1]; q = len(pos)
                for i, p in enumerate(row): pos += [p, (p[0], p[1] - 330, p[2])]; uv += [(i / 5, .02), (i / 5, .98)]
                for i in range(len(row) - 1):
                    q2 = q + 2 * i; t = [(q2, q2 + 1, q2 + 2), (q2 + 1, q2 + 3, q2 + 2)]; tri += [x[::-1] for x in t] if f else t
            s.side.append((pos, uv, tri))
    def stalk(s, d, side=0, r=130, deep=3600):
        """a bean stalk holding the track"""
        x, y, z = s.path.point(d, side); y -= 40; pos, uv, tri = [], [], []; n = 6
        for lv in range(3):
            for i in range(n + 1):
                a = 2 * math.pi * i / n; q = r * (1 + .25 * lv)
                pos.append((x + q * math.cos(a) + 60 * (lv == 1), y - deep * lv / 2, z + q * math.sin(a))); uv.append((i / n, lv * 2.0))
        for lv in range(2):
            for i in range(n):
                q = lv * (n + 1) + i; tri += [(q, q + 1, q + n + 1), (q + 1, q + n + 2, q + n + 1)]
        s.beans.append((pos, uv, tri, 0))
    def post(s, d, side, r=95, h=420):
        """a post in the way"""
        x, y, z = s.path.point(d, side); y -= 60; pos, uv, tri = [], [], []; n = 7
        for lv, (q, up) in enumerate(((r * 1.25, 0), (r, h * .5), (r * 1.1, h))):
            for i in range(n + 1): a = 2 * math.pi * i / n; pos.append((x + q * math.cos(a), y + up, z + q * math.sin(a))); uv.append((i / n, lv * .4))
        for lv in range(2):
            for i in range(n): q = lv * (n + 1) + i; tri += [(q, q + n + 1, q + 1), (q + 1, q + n + 1, q + n + 2)]
        c = len(pos); pos.append((x, y + h + 50, z)); uv.append((.5, .5))
        tri += [(c, 2 * (n + 1) + i + 1, 2 * (n + 1) + i) for i in range(n)]
        s.beans.append((pos, uv, tri, 1))
    def patch(s, d, side, ln, wd, tex, up=9, turns=1):
        """a picture lying on the road"""
        pos, uv, tri = [], [], []
        for i in range(3):
            for k in (-1, 1): pos.append(s.path.point(d + ln * (i / 2 - .5), side + k * wd / 2, up)); uv.append((i / 2 * turns, (k + 1) / 2))
        for i in (0, 2): tri += [(i, i + 1, i + 2), (i + 1, i + 3, i + 2)]
        s.deco.append(((pos, uv, tri), tex))
    def put(s, parts, d, side=0, up=0, yaw=0, size=1):
        """a model from the game's libraries, standing still"""
        x, y, z = s.path.point(d, side, up); a = s.path.at(d)[4] + yaw; c, n = math.cos(a) * size, math.sin(a) * size
        for (pos, uv, tri), tex in parts: s.deco.append((([(x + c * p[0] - n * p[2], y + p[1] * size, z + n * p[0] + c * p[2]) for p in pos], uv, tri), tex))
    def gadget(s, kind, d, side=0, up=0, a=0, b=0, c=0, model=None, solid=False):
        """see src/endless.c; model: what it looks like when it moves"""
        s.gad.append((kind, d, side, up, a, b, c, model, solid)); assert len(s.gad) <= 24, s.name
    def boost(s, d, side=0, power=4600, wd=300): s.patch(d, side, 420, wd, 'scorelevel_speedboost', turns=1); s.gadget('BOOST', d, side, 0, power, wd / 2 + 40, 210)
    def tramp(s, d, land, side=0, power=1900):
        s.put([(disc(210, 46), 'skybean_bullseye')], d, side); s.gadget('TRAMP', d, side, 0, power, 250, land)
    def ice(s, d, sides, up=0):
        for q in sides: s.gadget('ICE', d, q, 128 + up, model='ice')
    def hammer(s, d, side, phase=0): s.gadget('HAMMER', d, side, 60, phase, 2.6, model='hammer')
    def coin(s, d, side=0, up=110, big=False): s.objs.append(('O_e_big' if big else 'O_e_coin', s.path.point(d, side, up), 0))
    def coins(s, a, b, n, f=lambda t: 0, up=lambda t: 110):
        for i in range(n): t = i / (n - 1); s.coin(a + (b - a) * t, f(t), up(t))
    def ring(s, d, side=0, up=235, big=True): s.objs.append(('O_e_time' if big else 'O_e_timesmall', s.path.point(d, side, up), s.path.at(d)[4] - math.pi / 2))
    def bumper(s, d, side): s.objs.append(('O_bumper', s.path.point(d, side, 170), 0))
    def sweeper(s, d, ln, turn): s.spin.append((s.path.point(d, 0, 95), ln, turn))


def disc(r, h, n=12):
    pos = [(0, h, 0)] + [(r * math.cos(2 * math.pi * i / n), h, r * math.sin(2 * math.pi * i / n)) for i in range(n)]
    uv = [(.5, .5)] + [(.5 + .49 * math.cos(2 * math.pi * i / n), .5 + .49 * math.sin(2 * math.pi * i / n)) for i in range(n)]
    tri = [(0, 1 + (i + 1) % n, 1 + i) for i in range(n)]; q = len(pos)
    for i in range(n + 1): a = 2 * math.pi * i / n; pos += [(r * math.cos(a), h, r * math.sin(a)), (r * 1.15 * math.cos(a), -20, r * 1.15 * math.sin(a))]; uv += [(.02, .02), (.02, .06)]
    for i in range(n): j = q + 2 * i; tri += [(j, j + 2, j + 1), (j + 1, j + 2, j + 3)]
    return pos, uv, tri


def ball(r, n=8, m=5):
    pos, uv, tri = [], [], []
    for j in range(m + 1):
        b = math.pi * j / m
        for i in range(n + 1): a = 2 * math.pi * i / n; pos.append((r * math.sin(b) * math.cos(a), r * math.cos(b), r * math.sin(b) * math.sin(a))); uv.append((i / n * 2, j / m))
    for j in range(m):
        for i in range(n):
            q = j * (n + 1) + i
            if j: tri.append((q, q + 1, q + n + 1))
            if j < m - 1: tri.append((q + 1, q + n + 2, q + n + 1))
    return pos, uv, tri


def model(lib, name, turn=lambda p: (p[0], -p[2], p[1]), size=1):
    """a model out of one of the game's libraries as [(geometry, picture)], y up"""
    s = Scene(os.path.join(APP, 'data', lib + '.hgr')); al = s.mesh + s.dummy; out = {}
    def walk(i, m):
        for k, n in enumerate(al):
            if n.par != i: continue
            q = [sum(m[a * 4 + j] * n.m[j * 4 + c] for j in range(3)) + (m[a * 4 + 3] if c == 3 else 0) for a in range(3) for c in range(4)]
            for sh in n.shapes or []:
                sh = s.shapes[sh]; mt = s.mats[sh.mat]
                if not mt[3] or n.name.endswith('shadow'): continue
                f, v = sh.attrs[0][2], sh.attrs[0][3]; t = next(a for a in sh.attrs if a[0] == 'DT_TEX0')
                pos = [[v[j * 3 + c] * f[0] + f[1 + c] for c in range(3)] for j in range(sh.nv)]
                pos = [turn([sum(q[a * 4 + c] * p[c] for c in range(3)) + q[a * 4 + 3] for a in range(3)]) for p in pos]
                uv = [(t[3][j * 2] * t[2][0] + t[2][1], t[3][j * 2 + 1] * t[2][0] + t[2][2]) for j in range(sh.nv)]
                lo = [math.floor(min(u[c] for u in uv)) for c in (0, 1)]; uv = [(u[0] - lo[0], u[1] - lo[1]) for u in uv]
                out.setdefault(s.tex[mt[3][0][1]][0].rsplit('.', 1)[0], []).append(([tuple(x * size for x in p) for p in pos], uv, [tuple(sh.idx[j:j + 3]) for j in range(0, len(sh.idx), 3)]))
            walk(k, q)
    walk(next(i for i, n in enumerate(al) if n.name == name), [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0])
    return [(merge(v), k) for k, v in out.items()]


def models():
    """things that move: ready-made pictures and shapes"""
    return {
        'hammer': model('mushroom_objectlibrary', 'O_mushroom_hammer', lambda p: (p[2], p[0], p[1] + 1014), .74),     # the handle's end at 0, the arm along z
        'ice': [(ice_box(), 'icebox')], 'rock': [(ball(160), 'rockball')],
        'raft': model('hypno_objectlibrary', 'O_platform_big', size=1.05),
        'tile': [(box(420, 420, 60), 'mushroom_wood')],
    }
def ice_box():
    p, u, t = box(250, 250, 250); return p, [(a % 1.001, b) for a, b in u], t


def pieces():
    r = []
    def new(*a, **k): r.append(Piece(*a, **k)); return r[-1]
    p = new('hills', [(900, 0, .04, W), (900, 0, .40, W), (900, 0, .02, W), (900, 0, .40, W), (900, 0, S, W)])
    p.ribbon(0, p.path.len); p.coins(500, 2300, 4, lambda t: 120); p.coins(2700, 4200, 4, lambda t: -120); p.ring(2450); p.boost(700); p.boost(2500); p.stalk(1500); p.stalk(3600)
    for name, sg in (('left', -1), ('right', 1)):
        p = new(name, [(500, 0, .2, 1000), (3000, 75 * sg, .22, 1000), (600, 0, S, W)], weight=6, top=3100)
        p.ribbon(0, p.path.len, WALLS); p.coins(800, 3300, 7, lambda t: -sg * 260 * math.sin(math.pi * t)); p.ring(3650); p.boost(450, 0, 3300); p.ice(3350, [-sg * 330, -sg * 60]); p.stalk(1200); p.stalk(3000)
    p = new('snake', [(1100, -50, .2, 860), (2000, 100, .2, 860), (1900, -100, .2, 860), (1100, 50, S, W)], weight=6, top=3100)
    p.ribbon(0, p.path.len, WALLS); p.coins(600, 5500, 9, lambda t: 170 * math.sin(t * 9.4)); p.ring(3100); p.stalk(1500); p.stalk(4300)
    p = new('spiral', [(400, 0, .2, W), (9000, 360, .21, W), (500, 0, S, W)], weight=4, top=3100)
    p.ribbon(0, p.path.len, WALLS, step=560); p.coins(1000, 8800, 10, lambda t: -150); p.ring(5000); p.boost(500, 0, 3300); p.boost(4400, -150, 3300); p.ice(6800, [-280, 0]); p.stalk(2800, 0, 170); p.stalk(7000, 0, 170)
    p = new('fork', [(500, 0, .16, W), (4200, 0, .16, W), (500, 0, S, W)])
    P = p.path
    p.ribbon(0, 500); p.ribbon(4700, P.len)
    k = lambda d: math.sin(math.pi * (d - 500) / 4200) ** 2
    lane = lambda d: [(-1, -70, 110 * min(1, .3 + k(d)), .02), (-1, 0, 15, .2), (0, 0, 0, .5), (1, 0, 15, .8), (1, 70, 110 * min(1, .3 + k(d)), .98)]
    left = lambda d: [(-1, -110, 170, .02)] + lane(d)[1:4] + [(1, 70 * k(d), 45 + 75 * k(d), .98)]
    right = lambda d: [(-1, -70 * k(d), 45 + 75 * k(d), .02)] + lane(d)[1:4] + [(1, 110, 170, .98)]
    p.ribbon(500, 4700, left, 420, lambda d: (-225 - 620 * k(d), 225 + 60 * k(d)))       # wide and safe, with the time
    p.ribbon(500, 4700, right, 420, lambda d: (225 + 620 * k(d), 225 - 65 * k(d)))       # narrow and rich
    p.coins(1300, 3900, 9, lambda t: 225 + 620 * k(1300 + 2600 * t)); p.ring(2600, -845, 235, False); p.coin(2100, 225 + 620 * k(2100), 230, True); p.boost(3300, 225 + 620 * k(3300), 4600, 240); p.ice(3500, [-225 - 620 * k(3500) + q for q in (-130, 130)]); p.stalk(2600, -845); p.stalk(2600, 845, 100)
    p = new('jump', [(1300, 0, .30, W), (500, 0, -.05, W), (900, 0, .0, 1300, 0), (900, 0, .24, 1300, 560), (900, 0, S, W)])
    p.ribbon(0, 1800); p.ribbon(2700, p.path.len); p.gaps = [(1800, 2700)]
    p.coins(400, 1500, 3); p.coins(1850, 2750, 4, up=lambda t: 260 + 200 * math.sin(math.pi * (.2 + .8 * t)) - 0 * t); p.coin(2250, 0, 560, True); p.ring(3300, 0, 300); p.stalk(1100); p.stalk(3500)
    p = new('bumpers', [(600, 0, .1, 1500), (3400, 0, .1, 1500), (700, 0, S, W)], pace=2, top=3000)
    p.ribbon(0, p.path.len); p.bumper(1100, 260); p.bumper(2100, -300); p.bumper(3100, 280)
    p.coins(900, 3600, 7, lambda t: 430 * (-1 if int(t * 2.99) % 2 == 0 else 1)); p.ring(4000); p.stalk(1200, -300); p.stalk(3000, 300)
    p = new('arena', [(500, 0, .06, W), (1300, 0, .05, 2700), (1300, 0, .05, 1000), (500, 0, S, W)], level=1, pace=2, top=3000)
    p.ribbon(0, p.path.len, step=330); p.sweeper(1800, 950, 1)
    for i in range(8): a = i * math.pi / 4; p.coin(1800 + 760 * math.cos(a), 760 * math.sin(a))
    p.coin(1800, 0, 260, True); p.ring(3150); p.stalk(1800, 0, 260)
    p = new('beam', [(500, 0, .12, 400), (1200, 28, .12, 360), (1300, -56, .12, 360), (1200, 28, .12, 400), (500, 0, S, W)], level=2, pace=2, top=2300)
    p.ribbon(0, p.path.len, lambda d: road(.45 + .55 * max(0, 1 - min(d, p.path.len - d) / 500))); p.coins(700, 4000, 9); p.ring(2350, 0, 235, False); p.stalk(1500, 0, 80); p.stalk(3300, 0, 80)
    p = new('pipe', [(700, 0, .2, W), (3900, 0, .2, W), (700, 0, S, W)], top=4000)
    P2 = p.path; p.ribbon(0, P2.len, lambda d: pipe(ease(max(0, min(1, min(d, P2.len - d) / 700)))), 430)
    p.coins(900, 4300, 9, lambda t: 470 * math.sin(t * 12.56), lambda t: 110 + 170 * abs(math.sin(t * 12.56))); p.ring(4500); p.boost(600); p.boost(2600); p.stalk(1500); p.stalk(3700)
    p = new('steps', [(500, 0, .06, 1000)] + [(850, 0, .07, 1000, 170)] * 4 + [(700, 0, S, W, 170)], weight=6, pace=0)
    a = 0
    for b in p.path.cuts[1:]: p.ribbon(a, b - (0 if b == p.path.len else .01), step=600); a = b + .01
    for i in range(4): p.coin(620 + 850 * i, 0, 330); p.coin(900 + 850 * i, 0, 200)
    p.ring(3000); p.stalk(900); p.stalk(3000)
    p = new('slalom', [(500, 0, .15, 1150), (3600, 0, .16, 1150), (600, 0, S, W)], weight=6, pace=2, top=3000)
    p.ribbon(0, p.path.len)
    for i in range(5): q = -1 if i % 2 else 1; p.post(900 + 700 * i, q * 170); p.coin(900 + 700 * i, -q * 260); p.coin(1250 + 700 * i, 0)
    p.ring(4100); p.stalk(1300, -250); p.stalk(3200, 250)
    p = new('islands', [(900, 0, .10, 1200), (450, 0, .10, 1200, 0), (1100, 0, .08, 1200, 130), (450, 0, .10, 1200, 0), (1100, 0, .08, 1200, 130), (450, 0, .10, 1200, 0), (900, 0, S, W, 130)], level=2, weight=7, pace=2, top=2800)
    c = p.path.cuts; p.gaps = [(c[1], c[2]), (c[3], c[4]), (c[5], c[6])]
    for a, b in ((0, c[1]), (c[2] + .01, c[3]), (c[4] + .01, c[5]), (c[6] + .01, c[7])): p.ribbon(a, b, step=370); p.stalk((a + b) / 2, 0, 200)
    for a, b in p.gaps: p.coin((a + b) / 2, 0, 330, True)
    p.coin(1700); p.coin(2100); p.coin(3250); p.coin(3650); p.ring(c[4] + 550)
    # ---- the ones built around the game's machines
    p = new('rocket', [(700, 0, .34, 1000), (3900, 0, .26, 1000), (900, 0, S, W)], top=5600)
    p.ribbon(0, p.path.len, step=600)
    for i, q in enumerate((0, -260, 260, -260, 0)): p.boost(600 + 850 * i, q, 4600 + 250 * i)
    p.coins(900, 4300, 9, lambda t: 260 * (0, -1, -1, 1, 1, -1, -1, 0, 0)[int(t * 8 + .5)]); p.ring(4900); p.stalk(1500); p.stalk(3700)
    p = new('trampolines', [(800, 0, .1, 1200), (1000, 0, .06, 1300), (900, 0, .06, 1300), (1000, 0, .06, 1300), (900, 0, .06, 1300), (1000, 0, .06, 1300), (900, 0, S, W)], weight=12, top=2800)
    c = p.path.cuts; p.gaps = [(c[1], c[2]), (c[3], c[4]), (c[5], c[6])]
    for a, b in ((0, c[1]), (c[2] + .01, c[3]), (c[4] + .01, c[5]), (c[6] + .01, c[7])): p.ribbon(a, b, step=450); p.stalk((a + b) / 2, 0, 190)
    for i, (a, b) in enumerate(p.gaps):
        for q in (-330, 0, 330): p.tramp(a - 230, b + 330, q, 2000)
        for k in range(3): t = (k + 1) / 4; p.coin(a - 230 + t * (b - a + 560), 0, 110 + 2400 * t * (1 - t), k == 1)
    p.ring(c[4] + 450)
    p = new('cannon', [(900, 0, .10, 1100), (700, 0, .02, 1100), (6400, 0, .22, 1100), (1500, 0, .2, 1500), (800, 0, S, W)], weight=0, pace=3, top=3400)
    c = p.path.cuts; p.gaps = [(c[2], c[3])]
    p.ribbon(0, c[2]); p.ribbon(c[3], p.path.len); p.stalk(900, 0, 220); p.stalk(c[3] + 900, 0, 220)
    p.put(model('objectlibrary', 'O_cannon'), 1330, 0, 120, math.pi, 1.15)
    p.gadget('CANNON', 1330, 0, 0, 1500, c[3] + 500, 330)
    for i in range(9): t = (i + 1) / 10; p.coin(1330 + t * (c[3] + 500 - 1330), 0, 230 + 4 * 1500 * t * (1 - t), i == 4)
    for q in (-300, 300): p.ice(300, [q])
    p.ring(c[3] + 1500)
    p = new('hammers', [(600, 0, .12, 1000), (4200, 0, .13, 1000), (600, 0, S, W)], pace=2, top=2700)
    p.ribbon(0, p.path.len)
    for i in range(4): p.hammer(1000 + 1050 * i, -620 if i % 2 else 620, i * .9); p.coin(1000 + 1050 * i, 0); p.coin(1500 + 1050 * i, 200 if i % 2 else -200)
    p.ring(4850); p.stalk(1500); p.stalk(3900)
    p = new('boulders', [(700, 0, .16, 1500), (4600, 0, .17, 1500), (800, 0, S, W)], level=1, pace=2, top=3000)
    p.ribbon(0, p.path.len)
    for i, q in enumerate((-430, 30, 460)): p.gadget('ROCK', 5400, q, 160, 4900, 900 + 110 * i, i * .33, model='rock')
    p.coins(900, 5000, 10, lambda t: 420 * math.sin(t * 11)); p.ring(5300); p.stalk(1500, -300); p.stalk(3900, 300)
    p = new('icewalls', [(700, 0, .3, W), (3700, 0, .22, W), (700, 0, S, W)], weight=12, top=4400)
    p.ribbon(0, p.path.len); p.boost(500, 0, 4600, 420); p.boost(2500, 0, 4600, 420)
    for i in range(4): p.ice(1300 + 900 * i + (250 if i > 1 else 0), (-300, 0, 300))
    p.ice(1300, (-150, 150), 250); p.ice(3350, (-150, 150), 250)
    p.coins(900, 4300, 5); p.ring(4700); p.stalk(1500); p.stalk(3600)
    p = new('rafts', [(800, 0, .10, 1200), (1900, 0, .08, 1200), (1000, 0, .06, 1200), (1900, 0, .08, 1200), (1000, 0, S, W)], level=1, weight=9, pace=2, top=2200)
    c = p.path.cuts; p.gaps = [(c[1], c[2]), (c[3], c[4])]
    for a, b in ((0, c[1]), (c[2] + .01, c[3]), (c[4] + .01, c[5])): p.ribbon(a, b, step=450); p.stalk((a + b) / 2, 0, 200)
    for i, (a, b) in enumerate(p.gaps):
        p.gadget('RAFT', a + 500, 0, -45, 260, 1.1, i * 1.5, 'raft', True); p.gadget('RAFT', a + 1400, 0, 10, -260, 1.1, i * 1.5, 'raft', True)
        p.coin(a + 950, 0, 330, True)
    p.ring(c[2] + 500)
    p = new('crumble', [(800, 0, .10, 1100), (2940, 0, .07, 1100), (900, 0, S, W)], level=1, pace=2, top=2600)
    c = p.path.cuts; p.gaps = [(c[1], c[2])]; p.ribbon(0, c[1]); p.ribbon(c[2], p.path.len); p.stalk(400, 0, 200); p.stalk(c[2] + 450, 0, 200)
    for i in range(7):
        for q in (-1, 1):
            if (i, q) not in ((2, 1), (4, -1)): p.gadget('TILE', c[1] + 210 + 420 * i, q * 212, -40, .45, 215, 0, 'tile', True)
    p.coins(1000, 3500, 6, lambda t: 200 * (1 if int(t * 5.01) in (2, 3) else -1) if .3 < t < .9 else 0); p.ring(c[2] + 500)
    p = new('superjump', [(1500, 0, .42, W), (700, 0, -.22, W), (2600, 0, .10, 1500), (1500, 0, .24, 1500, 500), (700, 0, S, W)], top=4600)
    c = p.path.cuts; p.gaps = [(c[2], c[3])]; p.ribbon(0, c[2]); p.ribbon(c[3], p.path.len)
    p.boost(500, 0, 4600, 420); p.boost(1500, 0, 5000, 420); p.gadget('TRAMP', c[2] - 60, 0, 0, 1700, 620, c[3] + 500)
    for i in range(6): t = (i + 1) / 7; p.coin(c[2] + t * 3000, 0, 110 + 1900 * t * (1 - t), i == 3)
    p.ring(c[3] + 1000); p.stalk(900); p.stalk(c[3] + 700, 0, 220)
    return r


def merge(parts):
    pos, uv, tri = [], [], []
    for q in parts:
        n = len(pos); pos += q[0]; uv += q[1]; tri += [tuple(i + n for i in t) for t in q[2]]
    return pos, uv, tri


def box(ln, w, h):
    """a beam along x around the origin"""
    pos, uv, tri = [], [], []
    for ax, sg in ((1, 1), (1, -1), (0, 1), (0, -1), (2, 1), (2, -1)):
        o = [k for k in range(3) if k != ax]; q = len(pos); dim = (ln, h, w)
        for a, b in ((-1, -1), (1, -1), (1, 1), (-1, 1)):
            v = [0, 0, 0]; v[ax] = sg * dim[ax] / 2; v[o[0]] = a * dim[o[0]] / 2; v[o[1]] = b * dim[o[1]] / 2; pos.append(tuple(v))
            uv.append(((a + 1) / 2 * (3 if ax != 0 else 1), (b + 1) / 2))
        flip = (sg > 0) != (ax == 1)
        for t in ((0, 1, 2), (0, 2, 3)): tri.append(tuple(q + i for i in (t if flip else t[::-1])))
    return pos, uv, tri


NL = '\r\n'
def script(*l): return NL.join(l) + NL


def level(ps):
    s = Scene(os.path.join(APP, 'data', 'score_level01.hgr'))
    # parents as objects while things come and go
    allm = s.mesh + s.dummy
    for n in allm: n.up = allm[n.par] if n.par >= 0 else None
    drop = {'N_01', 'N_02', 'N_03', 'N_time', 'N_hidden', 'T_warp', 'T_unlink', 'T_linkun', 'T_rotateflower', 'T_addscore', 'T_complete', 'T_timer01'}
    def gone(n):
        while n: 
            if n.name in drop: return True
            n = n.up
        return False
    s.mesh = [n for n in s.mesh if not gone(n)]; s.dummy = [n for n in s.dummy if not gone(n)]
    used = sorted({i for n in s.mesh for i in n.shapes}); at = {o: i for i, o in enumerate(used)}
    s.shapes = [s.shapes[i] for i in used]
    for n in s.mesh: n.shapes = [at[i] for i in n.shapes]
    names = {n.name for n in s.mesh + s.dummy}; s.props = [p for p in s.props if p[0] in names]
    props = dict(s.props)
    props['D_start'] = props['D_start'].replace('onlineid=hsl1' + NL, '')
    props['T_maxspeed'] = script('state=2', 'a01=maxspeed,3000')
    props['T_settimer'] = script('state=2', 'a01=set,timer01,30')
    old = [p for p, _ in s.props]
    def prop(n, t): props[n] = t; old.append(n)
    def mesh(name, up, geo, m, text):
        s.shapes.append(Shape.make(*geo, m)); n = Node(name, None, -1, [len(s.shapes) - 1], 0x71); n.up = up; s.mesh.append(n); prop(name, text); return n
    def dummy(name, up=None, m=None, text=None, b=100):
        n = Node(name, m, -1, None, 0x31, 0, (-b, -b, -b, b, b, b)); n.up = up; s.dummy.append(n)
        if text: prop(name, text)
        return n
    away = lambda k: mat(SWAP, (-20000 - 900 * k, 25000, 0))
    MODELS = models(); done = {}; look = {}
    def picture(tex):
        """a material that shows one of the game's pictures"""
        if tex not in look:
            m = s.mats[ROAD]; names_ = [t[0].lower() for t in s.tex]
            if tex.lower() + '.tga' not in names_: s.tex.append([tex + '.tga', 0]); names_.append(tex.lower() + '.tga')
            s.mats.append(['e_' + tex, m[1], m[2], [['BASEMAP', names_.index(tex.lower() + '.tga')]], [[a, list(b)] for a, b in m[4]], [list(f) for f in m[5]]]); look[tex] = len(s.mats) - 1
        return look[tex]
    SOLID = script('collisionmesh=this', 'group=180482'); LOOK = script('perspectivecorrection=1')
    tris = []
    for i, p in enumerate(ps, 1):
        N = dummy('N_p%02d' % i, None, mat(SWAP, (0, 0, 0))); O = dummy('O_p%02d' % i, N, mat(BACK, (0, 0, 0))); t = 0
        g = merge(p.road); t += len(g[2]); mesh('road_p%02d' % i, O, g, ROAD, LOOK); mesh('col_p%02d' % i, O, g, PLAIN, SOLID)
        g = merge(p.side); t += len(g[2]); mesh('side_p%02d' % i, O, g, SIDE, LOOK)
        for hard, nm, tx in ((0, 'stalk', LOOK), (1, 'post', script('collisionmesh=this', 'perspectivecorrection=1'))):
            q = [b for b in p.beans if b[3] == hard]
            if q: g = merge(q); t += len(g[2]); mesh('%s_p%02d' % (nm, i), O, g, BEAN, tx)
        for j, (kind, pos, yaw) in enumerate(p.objs):
            lib = 'objectlibrary.hgr' if kind == 'O_bumper' else LIB
            dummy('O_x%02d_%02d' % (i, j), N, inside(mul(rot(yaw), SWAP), pos), script('load=%s,%s' % (lib, kind)), 62)
        for j, (pos, ln, turn) in enumerate(p.spin):
            n = 'O_spin%02d' % i; o = dummy(n, N, inside(rot(0), pos)); mesh('bar_p%02d' % i, o, box(ln * 2, 120, 150), WOOD, script('collisionmesh=this', 'perspectivecorrection=1')); t += 12
            dummy('T_spin%02d' % i, None, mat(SWAP, (3000 + 700 * i, 25000, 0)), script('state=2', 'a01=rotateobject,%s,%s,0,%d,0,6,1' % (n, n, 360 * turn), 'a02=jumptoaction,1'))
        for tex in sorted({x for _, x in p.deco}):
            g = merge([a for a, x in p.deco if x == tex]); t += len(g[2]); mesh('deco_%s_p%02d' % (tex, i), O, g, picture(tex), LOOK)
        for j, (kind, d, side, up, a, b, c, md, solid) in enumerate(p.gad):
            if not md: continue
            n = 'O_g%02d_%d' % (i, j); o = dummy(n, N, inside(rot(p.path.at(d)[4]), p.path.point(d, side, up)), script('perspectivecorrection=1'))
            for k, (g, tex) in enumerate(MODELS[md]):
                t += len(g[2]); q = Node('m_g%02d_%d_%d' % (i, j, k), None, -1, None, 0x71); q.up = o; key = (md, k)
                if key not in done: s.shapes.append(Shape.make(*g, picture(tex))); done[key] = len(s.shapes) - 1
                q.shapes = [done[key]]; s.mesh.append(q); prop(q.name, script('collisionmesh=this', 'perspectivecorrection=1') if solid else LOOK)
            if kind == 'ICE': dummy('T_g%02d_%d' % (i, j), None, away(4), script('a01=playsound,ice_break.wav', 'a02=particlefx,ice.prs,%s,m_g%02d_%d_0' % (n, i, j)))
        tris.append(t)
    dummy('D_respawn', next(n for n in s.dummy if n.name == 'N_skybox'), mat(rot(0), (0, 0, 0)))       # loose ones are dropped by the loader
    dummy('T_respawn', None, away(1), script('a01=setcamprops,0,0', 'a02=setobjectpos,G_balls_root,D_respawn', 'a03=speedmul,G_balls_root,0', 'a04=delay,0', 'a05=setcamprops,1,1'))
    for k, w in (('boost', 'bounce_fast.wav'), ('tramp', 'jump_basic.wav'), ('load', 'cannon_activate.wav'), ('shoot', 'cannon_shoot.wav'), ('hammer', 'collision_rock_heavy.wav'), ('tile', 'drop_platform.wav')):
        dummy('T_s_' + k, None, away(3), script('a01=playsound,' + w))
    dummy('T_timer01', None, away(2), script('a01=add,timer01,4'))
    every = s.mesh + s.dummy; no = {id(n): i for i, n in enumerate(every)}
    for n in every: n.par = no[id(n.up)] if n.up else -1
    s.props = [[n, props[n]] for n in old]
    s.still()
    s.write(os.path.join(APP, 'data', 'endless.hgr'))
    return tris


def library():
    """Score Level 1's coin and rings; back sooner, as a piece may come again"""
    s = Scene(os.path.join(APP, 'data', 'score_objectlibrary.hgr'))
    names = {'O_score_big': 'O_e_big', 'O_score_small': 'O_e_coin', 'O_time_big': 'O_e_time', 'O_time_big01': 'O_e_timesmall'}
    for n in s.dummy: n.name = names.get(n.name, n.name)
    for p in s.props:
        if p[0] == 'T_score_big': p[1] = p[1].replace('delay,7', 'delay,5').replace('addscore,6', 'addscore,6')
        if p[0] == 'T_score_small': p[1] = p[1].replace('delay,10', 'delay,5').replace('radius=135', 'radius=170').replace('addscore,10', 'addscore,2')
        if p[0] in ('T_time_big', 'T_time_big02'): p[1] = p[1].replace('delay,40', 'delay,6').replace('delay,25', 'delay,6')
    s.still(); s.write(os.path.join(APP, 'data', LIB))


def header(ps):
    o = ['/* made by tools/endless.py, do not edit */', '/* the middle line of each piece: way so far, x, y, z, half the width */',
         'typedef struct { float s, x, y, z, half; } TrackPoint;',
         'enum { G_BOOST, G_TRAMP, G_CANNON, G_HAMMER, G_ROCK, G_ICE, G_RAFT, G_TILE };','typedef struct { int kind, moves; float s, side, up, a, b, c; } Gadget;',
         'typedef struct { const char *name; int level, weight, pace, n, gadgets; float top, len, yaw; const TrackPoint *p; const Gadget *g; float gap[6]; } TrackPiece;']
    for i, p in enumerate(ps, 1):
        n = math.ceil(p.path.len / 250); q = [p.path.at(p.path.len * k / n) for k in range(n + 1)]
        o.append('static const TrackPoint track%02d[] = {%s};' % (i, ','.join('{%.1ff,%.1ff,%.1ff,%.1ff,%.0f}' % (a[0], a[1], a[2], a[3], a[5] / 2) for a in q)))
        p.n = n + 1
        o.append('static const Gadget gadgets%02d[] = {%s};' % (i, ','.join('{G_%s,%d,%s}' % (g[0], g[7] is not None, ','.join('%.2ff' % v for v in g[1:7])) for g in p.gad) or '{0,0,0,0,0,0,0,0}'))
    o.append('static const TrackPiece track[] = {')
    for i, p in enumerate(ps, 1):
        g = [v for a in p.gaps for v in a]; g += [0] * (6 - len(g))
        o.append('    { "%s", %d, %d, %d, %d, %d, %.1ff, %.1ff, %.6ff, track%02d, gadgets%02d, {%s} },' % (p.name, p.level, p.weight, p.pace, p.n, len(p.gad), p.top, p.path.len, p.path.p[-1][4], i, i, ','.join('%.0f' % v for v in g)))
    o.append('};\n#define PIECES %d\n#define CANNON_PIECE %d' % (len(ps), [p.name for p in ps].index('cannon') + 1))
    open(os.path.join(APP, 'src', 'endless_track.h'), 'w').write('\n'.join(o) + '\n')


def worlds():
    """the road, its sides and its stalks as they look in the other two worlds: src/worlds.h"""
    import struct
    from PIL import Image
    def pic(n): return ntx_read(os.path.join(APP, 'data', n + '.ntx')).convert('RGB')
    def raw(n):
        d = open(os.path.join(APP, 'data', n + '.ntx'), 'rb').read(); w, h, f, k = struct.unpack_from('<4H', d, 2)
        pal = struct.unpack_from('<%dH' % k, d, 14); return w, h, [pal[b] for b in d[14 + k * 2:14 + k * 2 + w * h]]
    def edged(mid, edge, lip, hedge=22):
        im = mid.resize((128, 128)); e = edge.resize((hedge, 128)); l = Image.new('RGB', (4, 128), lip)
        im.paste(e, (0, 0)); im.paste(e.transpose(Image.Transpose.FLIP_LEFT_RIGHT), (128 - hedge, 0)); im.paste(l, (hedge, 0)); im.paste(l, (124 - hedge, 0)); return im
    planks = pic('mushroom_bridge').crop((10, 0, 82, 128)); moss = pic('mushroom_grass').crop((90, 0, 166, 256))
    look = [(1, 'skybean_deco_road', (edged(planks, moss, (60, 34, 20)), edged(pic('hypno_checker'), pic('hypno_candybar'), (70, 20, 60)))),
            (2, 'skybean_decoration_beanside', (pic('mushroom_sidewall').resize((128, 32)), pic('hypno_side').resize((128, 32)))),
            (3, 'skybean_decoration_beanloop', (pic('mushroom_wood').resize((128, 128)), pic('hypno_candybar').resize((128, 128)))),
            (4, 'scorelevel_skybox_silhouettes', ())]
    o = ['/* made by tools/endless.py, do not edit */', 'typedef struct { int id, w, h; u32 sign; const u16 *px[2]; } World;']; t = []
    for i, n, alt in look:
        w, h, px = raw(n); sign = 2166136261
        for k in range(64): sign = ((sign ^ px[k * (w * h // 64)]) * 16777619) & 0xffffffff
        for k, im in enumerate(alt):
            assert im.size == (w, h), n
            v = [(r >> 3) << 11 | (g >> 2) << 5 | b >> 3 for r, g, b in im.getdata()]
            o.append('static const u16 world%d_%d[] __attribute__((aligned(4))) = {%s};' % (i, k + 1, ','.join(map(str, v))))
        t.append('    { %d, %d, %d, %#xu, { %s } },' % (i, w, h, sign, ', '.join('world%d_%d' % (i, k + 1) for k in range(2)) if alt else '0, 0'))
    open(os.path.join(APP, 'src', 'worlds.h'), 'w').write('\n'.join(o + ['static const World world[] = {'] + t + ['};']) + '\n')


def letters():
    """the game's own menu letters, those we write with, as ARGB 4444"""
    import struct
    from PIL import Image
    from hgr import ntx_read
    d = open(os.path.join(APP, 'data', 'FONT_MENU_MEDIUM.bin'), 'rb').read(); im = ntx_read(os.path.join(APP, 'data', 'FONT_MENU_MEDIUM.ntx'))
    want = ' !,-.0123456789:?ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz'
    W = Image.new('RGBA', (256, 128)); x = y = 0; rec = []
    for k in range((len(d) - 20) // 12):
        c, gx, gy, w, h, up = struct.unpack('>6h', d[20 + 12 * k:32 + 12 * k])
        if not 0 < c < 127 or chr(c) not in want: continue
        if x + w + 1 > 256: x, y = 0, y + 23
        assert y + h <= 128
        if h: W.paste(im.crop((gx, gy, gx + w, gy + h)), (x, y))
        rec.append((c, x, y, w, h, up)); x += w + 1
    px = [(a >> 4) << 12 | (r >> 4) << 8 | (g >> 4) << 4 | b >> 4 for r, g, b, a in W.getdata()]
    o = ['/* made by tools/endless.py from the game\'s font, do not edit */', 'typedef struct { unsigned char c, x, y, w, h; signed char up; } Letter;',
         'static const Letter letter[] = {%s};' % ','.join('{%d,%d,%d,%d,%d,%d}' % r for r in rec), 'static const unsigned short letterPx[256 * 128] = {']
    o += [','.join('%d' % v for v in px[i:i + 64]) + ',' for i in range(0, len(px), 64)] + ['};']
    open(os.path.join(APP, 'src', 'letters.h'), 'w').write('\n'.join(o) + '\n')


if __name__ == '__main__':
    ps = pieces(); t = level(ps); library(); header(ps); letters(); worlds()
    for p, n in zip(ps, t): print('%-11s %5.0f long %5.0f down %4d triangles %2d things level %d' % (p.name, p.path.len, -p.path.p[-1][2], n, len(p.objs) + len(p.gad), p.level))
