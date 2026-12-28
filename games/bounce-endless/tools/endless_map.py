#!/usr/bin/env python3
"""The endless level on the world map: its island, the road to it and the entry
itself, added to data/worldmap.hgr; the picture is data/endless_worldmap.ntx.

  tools/endless_map.py        (from the app's folder; original/worldmap_plain.hgr is
                               the map without it and stays as it is)"""
import math, os, struct, sys
from PIL import Image, ImageDraw, ImageFilter
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from hgr import Scene, Shape, Node, MARK, still, ws, ntx_write

APP = os.path.join(os.path.dirname(os.path.abspath(__file__)), '..')
K = 8                                   # drawn eight times as big
INK = (22, 24, 16)
RED, WHITE, LIME, GREEN, DEEP, WOOD = (214, 32, 38), (250, 246, 238), (184, 214, 30), (104, 160, 34), (38, 104, 58), (196, 150, 90)


class Pen:
    def __init__(s, w, h): s.im = Image.new('RGBA', (w * K, h * K)); s.d = ImageDraw.Draw(s.im)
    def blob(s, pts, fill, ink=2.2):
        p = [(x * K, y * K) for x, y in pts]
        if ink: s.line(pts + pts[:2], INK, ink * 2)
        s.d.polygon(p, fill=fill)
    def line(s, pts, fill, w):
        p = [(x * K, y * K) for x, y in pts]; s.d.line(p, fill=fill, width=max(1, int(w * K)), joint='curve'); r = w * K / 2
        for x, y in p: s.d.ellipse((x - r, y - r, x + r, y + r), fill=fill)
    def oval(s, x, y, a, b, fill, ink=2): 
        if ink: s.d.ellipse(((x - a - ink) * K, (y - b - ink) * K, (x + a + ink) * K, (y + b + ink) * K), fill=INK)
        s.d.ellipse(((x - a) * K, (y - b) * K, (x + a) * K, (y + b) * K), fill=fill)
    def clip(s, pts, paint):
        """paint(pen) shows only inside pts"""
        o = Pen(1, 1); o.im = Image.new('RGBA', s.im.size); o.d = ImageDraw.Draw(o.im); paint(o)
        m = Image.new('L', s.im.size); ImageDraw.Draw(m).polygon([(x * K, y * K) for x, y in pts], fill=255)
        a = Image.new('L', s.im.size); a.paste(o.im.getchannel('A'), (0, 0), m); o.im.putalpha(a); s.im.alpha_composite(o.im); s.d = ImageDraw.Draw(s.im)
    def small(s):
        w, h = s.im.size; im = s.im.convert('RGBa').resize((w // K, h // K), Image.LANCZOS).convert('RGBA')
        im.putalpha(im.getchannel('A').point(lambda a: 255 if a > 110 else 0)); return im


def smooth(pts, n=10, closed=True):
    """a round line through the points"""
    m = len(pts); r = []
    for i in range(m if closed else m - 1):
        g = lambda k: pts[(i + k) % m] if closed else pts[max(0, min(m - 1, i + k))]
        a, b, c, d = g(-1), g(0), g(1), g(2)
        for j in range(n):
            t = j / n; r.append(tuple(.5 * (2 * b[k] + (c[k] - a[k]) * t + (2 * a[k] - 5 * b[k] + 4 * c[k] - d[k]) * t * t + (3 * b[k] - a[k] - 3 * c[k] + d[k]) * t ** 3) for k in (0, 1)))
    return r if closed else r + [pts[-1]]


def chevrons(pen, pts, w, step=9.5, ink=2.0):
    """the candy road of the score levels along a line"""
    n = len(pts); acc = [0]
    for a, b in zip(pts, pts[1:]): acc.append(acc[-1] + math.dist(a, b))
    def at(d, side):
        d = max(0, min(acc[-1] - 1e-6, d)); i = max(0, min(n - 2, next(k for k in range(n) if acc[k] >= d or k == n - 1) - 1)); a, b = pts[i], pts[i + 1]
        l = math.dist(a, b) or 1; t = (d - acc[i]) / l; ux, uy = (b[0] - a[0]) / l, (b[1] - a[1]) / l
        return a[0] + ux * t * l - uy * side, a[1] + uy * t * l + ux * side
    L = acc[-1]; k = 160; edge = lambda q: [at(L * i / k, q) for i in range(k + 1)]
    pen.d.polygon([(x * K, y * K) for x, y in edge(-w / 2 - ink) + edge(w / 2 + ink)[::-1]], fill=INK)
    pen.d.polygon([(x * K, y * K) for x, y in edge(-w / 2) + edge(w / 2)[::-1]], fill=WHITE)
    d = -w / 2
    while d < L:
        q = [at(d, -w / 2), at(d + w * .42, 0), at(d, w / 2), at(d + step * .5, w / 2), at(d + step * .5 + w * .42, 0), at(d + step * .5, -w / 2)]
        pen.d.polygon([(x * K, y * K) for x, y in q], fill=RED); d += step
    hi = edge(-w / 2 + 1.1)
    pen.d.line([(x * K, y * K) for x, y in hi], fill=(255, 214, 206), width=int(.9 * K))


# the loop, also the way of the little ball on it: island picture coordinates
def loop(t):
    q = 1 + math.sin(t) ** 2
    return 58 + 44 * math.cos(t) / q, 37 - 62 * math.sin(t) * math.cos(t) / q - 5 * math.cos(t)


def island():
    p = Pen(116, 124)
    # beanstalk posts behind
    for x, y0, y1, bend in ((25, 48, 84, -4), (92, 40, 84, 5)):
        q = smooth([(x, y0), (x + bend, (y0 + y1) / 2), (x, y1)], 12, False); p.line(q, INK, 10.5); p.line(q, GREEN, 6.6); p.line([(a - 1.4, b) for a, b in q], LIME, 2.2)
        for i in range(2, len(q) - 2, 7): p.line([(q[i][0] - 2.6, q[i][1]), (q[i][0] + 2.6, q[i][1] + 1.6)], (58, 104, 24), 1)
    # the underside with its drips
    under = smooth([(9, 86), (12, 96), (20, 99), (24, 108), (32, 104), (39, 114), (48, 108), (57, 121), (67, 109), (76, 115), (83, 104), (92, 107), (97, 97), (106, 94), (108, 85), (58, 74)])
    p.blob(under, DEEP, 1.9)
    p.clip(under, lambda o: [o.line(smooth([(x, 88), (x + 1, 98), (x - 1, 118)], 8, False), (24, 76, 46), 2.4) for x in (20, 37, 55, 74, 92)] + [o.line([(8, 91), (30, 97), (58, 99), (86, 97), (110, 90)], (64, 140, 62), 4)])
    # the lawn
    lawn = smooth([(6, 84), (14, 75), (34, 70), (58, 68), (84, 70), (103, 75), (111, 83), (105, 91), (96, 89), (88, 95), (77, 91), (67, 97), (56, 92), (45, 97), (36, 91), (24, 94), (18, 89), (10, 91)])
    p.blob(lawn, GREEN, 1.9)
    p.clip(lawn, lambda o: [o.oval(58, 79, 49, 9.5, LIME, 0), o.oval(46, 77, 26, 4.6, (214, 238, 74), 0)])
    # grass and a pair of small mushrooms like the other islands have
    for x, y in ((15, 80), (101, 79), (72, 84), (35, 86)):
        for dx in (-2.6, 0, 2.6): p.line([(x, y), (x + dx, y - 5 + abs(dx) * .5)], INK, 1.3)
    for x, y, r in ((104, 72, 5), (12, 74, 4)):
        p.line([(x, y + 6), (x, y)], INK, 5); p.line([(x, y + 6), (x, y)], WHITE, 2.6); c = [(x - r, y), (x - r * .7, y - r * .9), (x, y - r * 1.25), (x + r * .7, y - r * .9), (x + r, y)]
        p.blob(smooth(c, 6), (238, 122, 32), 1.4); p.oval(x - 1, y - r * .6, 1.1, 1, WHITE, 0)
    # the endless road: the far strand first, then the near one over it
    N = 200; pt = [loop(2 * math.pi * i / N) for i in range(N + 1)]
    chevrons(p, pt[N // 8:N * 5 // 8 + 1], 12.5)
    chevrons(p, pt[N * 5 // 8:] + pt[1:N // 8 + 1], 12.5)
    chevrons(p, pt[N * 5 // 8 + 4:N * 7 // 8], 12.5)
    # a time ring around the left bend, and coins
    x, y = loop(math.pi * .97); x += 3
    for r, c, w in ((13.4, INK, 6.6), (11.9, (250, 176, 20), 3.4)): p.d.ellipse(((x - r) * K, (y - r) * K, (x + r) * K, (y + r) * K), outline=c, width=int(w * K))
    p.d.arc(((x - 11.4) * K, (y - 11.4) * K, (x + 11.4) * K, (y + 11.4) * K), 190, 290, fill=(255, 236, 130), width=int(1.3 * K))
    for x, y, r in ((58, 10, 6), (74, 8.5, 4.6), (43, 13, 4.6)):
        p.oval(x, y, r * .86, r, (250, 176, 20), 1.7); p.oval(x - .3, y, r * .5, r * .64, (255, 222, 92), 0); p.line([(x - r * .25, y - r * .3), (x - r * .25, y + r * .3)], (206, 120, 14), 1)
    # leaf flag on top of the right bend
    p.line([(98, 24), (101, 6)], INK, 3.6); p.line([(98, 24), (101, 7)], WOOD, 1.6)
    p.blob(smooth([(101, 5), (107, 1.5), (114, 5), (109, 8), (112, 13), (104, 12)], 6), (52, 190, 62), 1.5)
    return p.small()


LETTERS = {     # five high, drawn as strokes
    'E': [[(3, 0), (0, 0), (0, 4), (3, 4)], [(0, 2), (2.4, 2)]], 'N': [[(0, 4), (0, 0), (3, 4), (3, 0)]], 'D': [[(0, 0), (0, 4), (1.6, 4), (3, 2.8), (3, 1.2), (1.6, 0), (0, 0)]],
    'L': [[(0, 0), (0, 4), (2.8, 4)]], 'S': [[(3, .5), (2, 0), (.6, 0), (0, .9), (.6, 1.8), (2.4, 2.2), (3, 3.1), (2.4, 4), (1, 4), (0, 3.5)]]}
def plank():
    p = Pen(84, 30)
    for x in (16, 68): p.line([(x, 1), (x, 9)], INK, 3.4); p.line([(x, 1), (x, 9)], (90, 170, 40), 1.4)
    b = [(5, 9), (30, 7.6), (56, 8.6), (79, 7), (81, 16), (78, 25), (54, 26.4), (30, 25), (6, 27), (3, 18)]
    p.blob(b, WOOD, 1.9)
    p.clip(b, lambda o: [o.line([(4, y), (30, y - 1), (58, y + .6), (82, y - .6)], (164, 116, 62), .8) for y in (12.2, 17.4, 22.6)] + [o.line([(4, 9.8), (80, 8.4)], (232, 194, 134), 1.5)])
    x = 10.5
    for pas in (0, 1):
        x = 11
        for ch in 'ENDLESS':
            for st in LETTERS[ch]: p.line([(x + a * 2.15, 12.2 + c * 2.35 + .3 * math.sin(x)) for a, c in st], INK if not pas else WHITE, 4.6 if not pas else 2.2)
            x += 9.3
    return p.small()


ROAD = [(6, 98), (30, 98), (45, 92), (52, 78), (46, 60), (38, 44), (42, 26), (48, 6)]
def road():
    p = Pen(66, 112); chevrons(p, smooth(ROAD, 12, False), 16, 13, 2.2); return p.small()


def bridge():
    p = Pen(66, 24); chevrons(p, [(i, 12 - 2.5 * math.sin(math.pi * i / 66)) for i in range(0, 67, 3)], 15, 13, 2.2); return p.small()


def ball():
    p = Pen(16, 16); p.oval(8, 8, 5.6, 5.6, (232, 24, 16), 1.6); p.oval(6.2, 5.8, 1.8, 1.4, (255, 190, 170), 0); return p.small()


def picture():
    W = Image.new('RGBA', (256, 256)); spots = {}
    for nm, im, at in (('island', island(), (2, 2)), ('road', road(), (122, 2)), ('plank', plank(), (122, 120)), ('ball', ball(), (212, 120)), ('bridge', bridge(), (122, 156))):
        W.paste(im, at); spots[nm] = (*at, *im.size)
    return W, spots


# where the pictures go on the map: their middle, x and height
PLACE = {'island': (-19, 222), 'road': (-22, 118), 'plank': (-19, 157), 'bridge': (-80, 190)}
ENTRY = (-19, 32, 192); CORNER = (-26, 32, 84)


def add():
    W, spots = picture(); ntx_write(os.path.join(APP, 'data', 'endless_worldmap.ntx'), W, True)
    s = Scene(os.path.join(APP, 'original', 'worldmap_plain.hgr'))
    d = s.sec678; o = d.index(MARK + b'\x08') + 4; total = struct.unpack('>I', d[o:o + 4])[0]; o += 4; recs = []
    order = [n.name for n in s.mesh] + ['Camera240x320', 'Camera320x240'] + [n.name for n in s.dummy]; assert total == len(order)
    cut = [o]                           # moving nodes have longer ones: each begins with its node's name
    for nx in order[1:]: cut.append(d.index(ws(nx), cut[-1] + 60))
    recs = [d[a:b] for a, b in zip(cut, cut[1:] + [len(d)])]; assert d[o:].startswith(ws(order[0]))
    s.tex.append(['endless_worldmap.tga', s.tex[-1][1]])
    like = next(m for m in s.mats if m[0] == 'sddss'); s.mats.append(['endless_mat', like[1], like[2], [['BASEMAP', len(s.tex) - 1]], like[4], like[5]]); mat = len(s.mats) - 1
    nm, nd = len(s.mesh), len(s.dummy); mesh, dummy = [], []
    turn = lambda x, y, z: [1, 0, 0, x, 0, 0, -1, y, 0, 1, 0, z]
    first = nm + 5 + s.ncam + nd        # the entry: the first new dummy, after five new meshes
    def quad(name, pic, m, par=-1):
        x, y, w, h = spots[pic]; pos = [(-w / 2, -h / 2, 0), (w / 2, -h / 2, 0), (w / 2, h / 2, 0), (-w / 2, h / 2, 0)]
        u = lambda a, b: (a / 256, b / 256)
        s.shapes.append(Shape.make(pos, [u(x, y + h), u(x + w, y + h), u(x + w, y), u(x, y)], [(0, 1, 2), (0, 2, 3)], mat))
        mesh.append(Node(name, m, par, [len(s.shapes) - 1], 0x71))
    flat = lambda x, y, z: [1, 0, 0, x, 0, 1, 0, y, 0, 0, 1, z]
    quad('road_endless', 'road', turn(PLACE['road'][0], -14, PLACE['road'][1]))
    quad('bridge_endless', 'bridge', turn(PLACE['bridge'][0], -14, PLACE['bridge'][1]))
    quad('endless_plank', 'plank', flat(PLACE['plank'][0] - ENTRY[0], PLACE['plank'][1] - ENTRY[2], 33), first)
    quad('endless_island', 'island', flat(PLACE['island'][0] - ENTRY[0], PLACE['island'][1] - ENTRY[2], 32), first)
    quad('endless_ball', 'ball', flat(0, 30, 31), first)
    def spot(name, at, text): dummy.append(Node(name, turn(*at), -1, None, 0x31, 0, s.dummy[0].box)); s.props.append([name, text])
    spot('D_endless', ENTRY, 'load=endless.hgr\r\ndown=D_endless_path02\r\nleft=D_skybean01\r\nscorelevel=4\r\nanim01=bounce_hover,1')
    spot('D_endless_path01', CORNER, 'next=D_endless'); spot('D_endless_path02', CORNER, 'next=D_score01')
    for p in s.props:
        if p[0] == 'D_score01': p[1] = p[1].replace('left=', 'up=D_endless_path01\r\nleft=')
        if p[0] == 'D_skybean01': p[1] = p[1].replace('left=', 'right=D_endless\r\nleft=')     # it lies right beside it
    for n in s.mesh + s.dummy:
        if n.par >= nm: n.par += len(mesh)
    s.mesh += mesh; s.dummy += dummy
    recs = recs[:nm] + [still(n) for n in mesh] + recs[nm:] + [still(n) for n in dummy]
    s.sec678 = d[:d.index(MARK + b'\x08') + 4] + struct.pack('>I', len(recs)) + b''.join(recs)
    s.write(os.path.join(APP, 'data', 'worldmap.hgr'))
    return W


if __name__ == '__main__':
    W = add()
    if len(sys.argv) > 1: b = Image.new('RGBA', W.size, (70, 180, 240, 255)); b.alpha_composite(W); b.resize((1024, 1024), Image.NEAREST).save(sys.argv[1])
