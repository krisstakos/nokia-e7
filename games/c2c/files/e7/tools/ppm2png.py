#!/usr/bin/env python3
"""ppm2png.py IN.ppm... : writes IN.png next to each P6 PPM (stdlib only).
With --sheet OUT.png, also tiles all inputs into one contact sheet (4 per row,
half size)."""
import struct, sys, zlib


def read_ppm(path):
    data = open(path, "rb").read()
    parts, pos = [], 0
    while len(parts) < 4:
        while data[pos:pos + 1].isspace():
            pos += 1
        end = pos
        while not data[end:end + 1].isspace():
            end += 1
        parts.append(data[pos:end])
        pos = end
    pos += 1
    w, h = int(parts[1]), int(parts[2])
    return w, h, data[pos:pos + w * h * 3]


def write_png(path, w, h, rgb):
    raw = b"".join(b"\0" + rgb[y * w * 3:(y + 1) * w * 3] for y in range(h))
    chunk = lambda t, d: struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xffffffff)
    open(path, "wb").write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
                           + chunk(b"IDAT", zlib.compress(raw, 6)) + chunk(b"IEND", b""))


args = sys.argv[1:]
sheet = None
if "--sheet" in args:
    k = args.index("--sheet")
    sheet = args[k + 1]
    del args[k:k + 2]
imgs = []
for p in args:
    w, h, rgb = read_ppm(p)
    write_png(p[:-4] + ".png", w, h, rgb)
    imgs.append((w, h, rgb))
if sheet and imgs:
    tw, th, cols = 320, 180, 4
    rows = (len(imgs) + cols - 1) // cols
    W, H = tw * cols, th * rows
    out = bytearray(W * H * 3)
    for i, (w, h, rgb) in enumerate(imgs):
        ox, oy = (i % cols) * tw, (i // cols) * th
        for y in range(th):
            sy = y * h // th
            for x in range(tw):
                sx = x * w // tw
                s = (sy * w + sx) * 3
                d = ((oy + y) * W + ox + x) * 3
                out[d:d + 3] = rgb[s:s + 3]
    write_png(sheet, W, H, bytes(out))
