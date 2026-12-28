#!/usr/bin/env python3
"""Byte-pair compress an uncompressed E32 image (the format ROFS1 files use).

usage: e32bytepair.py in.dll out.dll

Code section and the rest (data, imports, relocations) are separate blobs, each split
into 4 KB pages. Every page: [npairs][marker][pair table][data]. Tokens are byte values
absent from the page, so nothing needs escaping and the marker never occurs in the data.
Decoder: firmware/tools/e32decomp.py (bp_blob), which reads the firmware's own files.
"""
import struct, sys
from collections import Counter

BYTEPAIR = 0x102822AA
PAGE = 0x1000


def crc32_symbian(b):
    crc = 0
    for x in b:
        crc ^= x
        for _ in range(8):
            crc = (crc >> 1) ^ (0xEDB88320 if crc & 1 else 0)
    return crc


def page(src):
    data = bytes(src)
    free = [v for v in range(256) if v not in set(data)]
    if len(free) < 2:
        return bytes([0]) + data
    marker = free.pop()
    pairs = []                                   # (token, a, b)
    while free:
        cnt = Counter(zip(data, data[1:]))
        if not cnt: break
        (a, b), k = cnt.most_common(1)[0]
        cost = 3 if len(pairs) < 32 else 2        # 32nd pair: table 93 -> 96 bytes (mask form)
        if k <= cost: break
        t = free.pop(0)
        new = data.replace(bytes([a, b]), bytes([t]))
        if len(data) - len(new) <= cost:
            break
        data = new
        pairs.append((t, a, b))
    n = len(pairs)
    if n == 0:
        return bytes([0]) + bytes(src)
    out = bytearray([n, marker])
    if n < 32:
        for t, a, b in pairs: out += bytes([t, a, b])
    else:
        mask = bytearray(32)
        for t, _, _ in pairs: mask[t >> 3] |= 1 << (t & 7)
        out += mask
        for t, a, b in sorted(pairs): out += bytes([a, b])
    out += data
    if len(out) >= len(src) + 1:
        return bytes([0]) + bytes(src)
    return bytes(out)


def blob(data):
    pages = [page(data[i:i + PAGE]) for i in range(0, len(data), PAGE)]
    idx = struct.pack('<iiH', 10 + 2 * len(pages) + sum(map(len, pages)), len(data), len(pages))
    idx += struct.pack('<%dH' % len(pages), *map(len, pages))
    return idx + b''.join(pages)


def compress(raw):
    u32 = lambda o: struct.unpack_from('<I', raw, o)[0]
    assert raw[16:20] == b'EPOC' and u32(0x1c) == 0, 'need an uncompressed E32 image'
    co, cs = u32(0x64), u32(0x30)
    body = raw[co:]
    hdr = bytearray(raw[:co])
    struct.pack_into('<I', hdr, 0x1c, BYTEPAIR)
    struct.pack_into('<I', hdr, 0x7c, len(body))
    struct.pack_into('<I', hdr, 0x14, 0xc90fdaa2)
    struct.pack_into('<I', hdr, 0x14, crc32_symbian(hdr[:0x9c]))
    return bytes(hdr) + blob(body[:cs]) + (blob(body[cs:]) if len(body) > cs else b'')


if __name__ == '__main__':
    raw = open(sys.argv[1], 'rb').read()
    out = compress(raw)
    open(sys.argv[2], 'wb').write(out)
    print('%s: %d -> %d bytes' % (sys.argv[2], len(raw), len(out)))
