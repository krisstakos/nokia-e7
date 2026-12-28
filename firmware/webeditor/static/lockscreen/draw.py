#!/usr/bin/env python3
"""Draw the four clock previews of the editor (sans, title, digi, off). Needs Pillow and the Open Sans fonts."""
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont

FONTS = '/usr/share/fonts/truetype/open-sans/OpenSans-%s.ttf'
SEG = {'2': 'abged', '1': 'bc', '3': 'abgcd', '0': 'abcdef'}


def background():
    im = Image.new('RGB', (360, 640)); px = im.load()
    for y in range(640):
        for x in range(360):
            t = (x + y) / 1000; px[x, y] = (int(18 + 60 * t), int(24 + 30 * t), int(62 + 70 * (1 - t)))
    return im


def segments(d, x, y, digit, w=26, h=50, t=5):
    m = y + h // 2
    box = {'a': (x, y, x + w, y + t), 'g': (x, m - 2, x + w, m + 3), 'd': (x, y + h - t, x + w, y + h), 'f': (x, y, x + t, m),
           'b': (x + w - t, y, x + w, m), 'e': (x, m, x + t, y + h), 'c': (x + w - t, m, x + w, y + h)}
    for s in SEG[digit]: d.rectangle(box[s], fill='white')


for name in ('sans', 'title', 'digi', 'off'):
    im = background(); d = ImageDraw.Draw(im); font = lambda style, size: ImageFont.truetype(FONTS % style, size)
    text = lambda x, y, s, f: d.text((x, y), s, font=f, fill='white', anchor='mm')
    if name == 'digi':
        for x, c in ((108, '2'), (144, '1'), (194, '3'), (230, '0')): segments(d, x, 66, c)
        d.rectangle((180, 80, 184, 84), fill='white'); d.rectangle((180, 98, 184, 102), fill='white')
    elif name != 'off': text(180, 90, '21:30', font('Bold' if name == 'title' else 'Light', 60))
    if name != 'off': text(180, 142, 'Monday 14 December', font('Regular', 15))
    text(180, 206, 'Enter lock code', font('Regular', 14))
    for i in range(5): d.ellipse((130 + i * 22, 232, 142 + i * 22, 244), fill='white' if i < 2 else None, outline='white')
    for i, k in enumerate('123456789 0'): text(84 + i % 3 * 96, 326 + i // 3 * 82, k, font('Light', 34))
    text(84, 572, '<', font('Light', 30))
    im.save(Path(__file__).with_name(name + '.jpg'), quality=88)
