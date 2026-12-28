#!/usr/bin/env python3
"""Generates the launcher icon candidates (icon-1.svg ... icon-8.svg) and preview.png.

Flat, no gradients or highlights, round Symbian Belle tile. An original stylised fox head
(not a character from any game). Only polygons and circles are emitted, which the Symbian
icon converter (mifconv) handles; the same shapes feed the PNG preview.
Run:  python3 gen_icons.py   (needs Pillow for the preview)
"""
import math, re, os

HERE = os.path.dirname(os.path.abspath(__file__))
# the round tile: the same polygon-approximated circle the other apps' icons use
SENSORS = os.path.join(HERE, '..', '..', '..', 'sensors', 'appicon.svg')
m = re.search(r'<path d="(M86\.00,44\.00 .*? Z)"', open(SENSORS).read())
TILE = [tuple(map(float, p.split(','))) for p in re.findall(r'[ML]([\d.]+,[\d.]+)', m.group(1))]

def chaikin(pts, it=2, r=0.2):
    for _ in range(it):
        out = []
        for i in range(len(pts)):
            a, b = pts[i], pts[(i + 1) % len(pts)]
            out.append((a[0] + (b[0] - a[0]) * r, a[1] + (b[1] - a[1]) * r))
            out.append((a[0] + (b[0] - a[0]) * (1 - r), a[1] + (b[1] - a[1]) * (1 - r)))
        pts = out
    return pts

def mirror(right):                      # right half (top centre -> bottom centre) -> closed outline
    left = [(88 - x, y) for (x, y) in reversed(right[1:-1])]
    return right + left

HEAD_R = [(44, 25), (52, 27), (67, 13), (71, 38), (77, 50), (68, 58), (58, 68), (44, 77)]
HEAD = chaikin(mirror(HEAD_R), 1, 0.18)
CHEEKS_R = [(44, 57), (58, 49), (74, 50), (68, 58), (58, 68), (44, 77)]
CHEEKS = chaikin(mirror(CHEEKS_R), 1, 0.15)
EAR_R = [(63, 21), (62, 33), (55, 29)]
EAR_L = [(88 - x, y) for (x, y) in EAR_R]
NOSE = [(39.5, 67), (48.5, 67), (44, 73.5)]

VARIANTS = [   # name, tile, head, ear inner, cheeks, dark, rim
    ('Teal',        '#1f9e98', '#ff8a1f', '#8f3a0c', '#fff4e4', '#2a1710', None),
    ('Navy',        '#1d2a4a', '#ff8a1f', '#8f3a0c', '#fff4e4', '#1a1210', None),
    ('Sun',         '#ffc83d', '#e8590c', '#6e2a08', '#fff4e4', '#2a1710', None),
    ('Jungle',      '#2f9e44', '#ff8a1f', '#8f3a0c', '#fff4e4', '#1f1410', None),
    ('Violet',      '#6f4bd8', '#ff9a2e', '#8f3a0c', '#fff4e4', '#1f1410', None),
    ('Graphite',    '#2b2b30', '#ff8a1f', '#8f3a0c', '#f1e6d6', '#15100e', None),
    ('Orange night','#ff8a1f', '#3a1f12', '#ff8a1f', '#f6d9b0', '#fff4e4', None),
    ('Light + rim', '#f1f3f5', '#ff8a1f', '#8f3a0c', '#ffe8cc', '#2a1710', '#ff8a1f'),
]

def shapes(v):
    name, tile, head, ear, cheek, dark, rim = v
    s = [('poly', TILE, tile)]
    if rim: s.append(('ring', (44, 44, 39.5, 3.0), rim))
    s += [('poly', HEAD, head), ('poly', EAR_R, ear), ('poly', EAR_L, ear),
          ('poly', CHEEKS, cheek), ('circle', (33, 41, 3.6), dark), ('circle', (55, 41, 3.6), dark),
          ('poly', NOSE, dark)]
    return s

def to_svg(v):
    out = ['<svg xmlns="http://www.w3.org/2000/svg" width="88" height="88" viewBox="0 0 88 88">']
    for kind, g, col in shapes(v):
        if kind == 'poly':
            d = 'M' + ' L'.join('%.2f,%.2f' % p for p in g) + ' Z'
            out.append('<path d="%s" fill="%s"/>' % (d, col))
        elif kind == 'circle':
            out.append('<circle cx="%g" cy="%g" r="%g" fill="%s"/>' % (g + (col,)))
        elif kind == 'ring':
            out.append('<circle cx="%g" cy="%g" r="%g" fill="none" stroke="%s" stroke-width="%g"/>' % (g[0], g[1], g[2], col, g[3]))
    out.append('</svg>')
    return '\n'.join(out) + '\n'

for i, v in enumerate(VARIANTS, 1):
    open(os.path.join(HERE, 'icon-%d.svg' % i), 'w').write(to_svg(v))

try:
    from PIL import Image, ImageDraw, ImageFont
except ImportError:
    raise SystemExit('wrote the SVGs; install Pillow for the preview')

SS = 6
def render(v, size):
    n = 88 * SS
    im = Image.new('RGBA', (n, n), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    for kind, g, col in shapes(v):
        if kind == 'poly':
            d.polygon([(x * SS, y * SS) for x, y in g], fill=col)
        elif kind == 'circle':
            cx, cy, r = g
            d.ellipse([(cx - r) * SS, (cy - r) * SS, (cx + r) * SS, (cy + r) * SS], fill=col)
        elif kind == 'ring':
            cx, cy, r, w = g
            d.ellipse([(cx - r - w/2) * SS, (cy - r - w/2) * SS, (cx + r + w/2) * SS, (cy + r + w/2) * SS], outline=col, width=int(w * SS))
    return im.resize((size, size), Image.LANCZOS)

cols = 4
cell_w, cell_h = 220, 270
sheet = Image.new('RGB', (cols * cell_w, 2 * cell_h), '#4a4f57')
d = ImageDraw.Draw(sheet)
font = ImageFont.load_default()
for i, v in enumerate(VARIANTS):
    x0, y0 = (i % cols) * cell_w, (i // cols) * cell_h
    big = render(v, 160)
    sheet.paste(big, (x0 + 30, y0 + 20), big)
    small = render(v, 48)                       # launcher-grid size
    sheet.paste(small, (x0 + 30, y0 + 200), small)
    small2 = render(v, 32)
    sheet.paste(small2, (x0 + 92, y0 + 208), small2)
    d.text((x0 + 150, y0 + 214), '%d  %s' % (i + 1, v[0]), fill='#ffffff', font=font)
sheet.save(os.path.join(HERE, 'preview.png'))
print('wrote', len(VARIANTS), 'icons and preview.png')
