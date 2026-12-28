#!/usr/bin/env python3
"""Carve every embedded 7z archive out of a binary (e.g. a Qt SDK installer).

    carve-7z.py <input> <outdir>

Qt Installer Framework installers store each component as a plain 7z archive
inside the .exe. A 7z archive starts with a 32-byte signature header that
records where its end header is, so each archive's exact length is known. The
header's own CRC is checked, so random byte matches are rejected.
"""
import mmap
import os
import struct
import sys
import zlib

SIG = b"7z\xbc\xaf\x27\x1c"


def main(src, outdir):
    os.makedirs(outdir, exist_ok=True)
    n = 0
    with open(src, "rb") as f, mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ) as m:
        size = len(m)
        pos = m.find(SIG)
        while pos != -1:
            hdr = m[pos:pos + 32]
            ok = len(hdr) == 32
            if ok:
                crc, = struct.unpack_from("<I", hdr, 8)
                ok = zlib.crc32(hdr[12:32]) & 0xFFFFFFFF == crc
            if ok:
                off, length, _ = struct.unpack_from("<QQI", hdr, 12)
                total = 32 + off + length
                ok = 32 < total and pos + total <= size
            if ok:
                out = os.path.join(outdir, "%04d_%010x.7z" % (n, pos))
                with open(out, "wb") as o:
                    o.write(m[pos:pos + total])
                n += 1
                pos = m.find(SIG, pos + total)
            else:
                pos = m.find(SIG, pos + 1)
    print("carved %d archive(s) into %s" % (n, outdir))
    return 0 if n else 1


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    sys.exit(main(sys.argv[1], sys.argv[2]))
