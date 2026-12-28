#!/usr/bin/env python3
"""pack.py DATA_DIR bounce.pak: all game files in one, names sorted (platform.c)"""
import os, struct, sys
src, out = sys.argv[1:3]
# An entry is measured by the text it has when its page opens and cut there: the
# spaces make "on" as wide as "off".
TEXT = {'MI_OPTIONS_KEYS': 'Gamepad', 'MI_OPTIONS_DISPLAY': 'Motion: off', 'MI_MAIN_NGAGE': ' Motion: on ',
        'MI_DISPLAY_ORIENTATION_DEFAULT': 'Smoothing: off', 'MI_DISPLAY_ORIENTATION_LEFT': ' Smoothing: on '}


def texts(d):
    """localization.bin: names, languages (id, name, offset), then each one's texts"""
    def strings(o, n):
        r = []
        for _ in range(n):
            k = struct.unpack_from('>H', d, o)[0]; r.append(d[o + 2:o + 2 + k]); o += 2 + k
        return r, o
    pack = lambda l: b''.join(struct.pack('>H', len(s)) + s for s in l)
    count = struct.unpack_from('>H', d, 0)[0]
    assert count == 143, 'unknown localization.bin'
    names, o = strings(4, count)
    nlang = struct.unpack_from('>H', d, o)[0]
    langs, p = strings(o + 2 + 2 * nlang, nlang)
    offs = struct.unpack_from('>%dI' % nlang, d, p); base = p + 4 * nlang
    body, new = b'', []
    for at in offs:
        t, _ = strings(base + at, count)
        for k, v in TEXT.items(): t[names.index(k.encode())] = v.encode()
        new.append(len(body)); body += pack(t)
    return d[:p] + struct.pack('>%dI' % nlang, *new) + body
files = sorted((n.encode(), open(os.path.join(src, n), 'rb').read()) for n in os.listdir(src))
off, head, body = 8 + 56 * len(files), b'', b''
for name, d in files:
    assert len(name) < 48, name
    if name == b'localization.bin':
        d = texts(d)
    if name == b'bottom_middle.ntx':                # the upright menu's lower border
        d = d[:12] + bytes(len(d) - 12)
    d_ = d + bytes(-len(d) % 4)
    head += struct.pack('<48sII', name, off + len(body), len(d)); body += d_
open(out, 'wb').write(b'BBPK' + struct.pack('<I', len(files)) + head + body)
print('%s: %d files, %d bytes' % (out, len(files), 8 + len(head) + len(body)))
