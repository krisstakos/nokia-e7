#!/usr/bin/env python3
"""Put the DualShock 3 redirects into the user's own copy of NFS Shift HD.

patch.py KEYS_EXE ORIGINAL_S3E OUT_DIR
KEYS_EXE: NFSShift.exe from out/nfs-shift-keys (already loads an edited .s3e).
Writes NFSShift.exe and NFSShift.s3e. e7p.dll (nfspad.cpp) goes next to the exe.
"""
import lzma, os, struct, subprocess, sys, tempfile

exe_in, s3e_in, out = sys.argv[1:4]

def crc(b):
    c = 0
    for x in b:
        c ^= x
        for _ in range(8): c = (c >> 1) ^ (0xEDB88320 if c & 1 else 0)
    return c

# ---- exe: import e7p.dll in place of hal.dll, call it once per frame
d = bytearray(open(exe_in, 'rb').read())
code = struct.unpack_from('<I', d, 0x64)[0]
def header_crc():
    h = bytearray(d[:code]); struct.pack_into('<I', h, 0x14, 0xc90fdaa2); return crc(h)
assert header_crc() == struct.unpack_from('<I', d, 0x14)[0]
old, new = b'hal{000a0000}[100039e8].dll\0', b'e7p{000a0000}[e1a570d7].dll\0'
assert d.count(old) == 1 and len(old) == len(new)
d = bytearray(d.replace(old, new))
def thumb_bl(at, to, x=0):      # x=1: blx to ARM code
    o = to - ((at + 4) & ~3 if x else at + 4)
    return struct.pack('<HH', 0xF000 | (o >> 12) & 0x7ff, (0xE800 if x else 0xF800) | (o >> 1) & 0x7ff)
STUB = 0x9714                   # the exe's import stub of that one function (ARM)
at = 0x30baa                    # s3eKeyboardUpdate: "is the keyboard there" check, always true in this game
f = code + at - 0x8000
was = struct.pack('<H', 0x2020) + thumb_bl(at + 2, 0x2829c) + struct.pack('<HHHH', 0x2800, 0xD101, 0x2001, 0xBD70)
assert d[f:f + 14] == was, d[f:f + 14].hex()
d[f:f + 14] = struct.pack('<HH', 0x200E, 0x0200) + thumb_bl(at + 4, STUB, 1) + struct.pack('<HHH', *[0x46C0] * 3)  # r0 = 0xE00
# s3eDebugOutputString (does nothing here) becomes the way from the game code to e7p.dll
at = 0x26cc0; f = code + at - 0x8000
assert d[f:f + 6] == struct.pack('<HHH', 0xB530, 0xB0FF, 0x0005)
d[f:f + 8] = struct.pack('<HHI', 0x4778, 0x46C0, 0xEA000000 | (STUB - (at + 4) - 8) >> 2 & 0xffffff)    # bx pc; b STUB
struct.pack_into('<I', d, 0x14, header_crc())
open(out + '/NFSShift.exe', 'wb').write(d)

# ---- s3e
raw = lzma.LZMADecompressor(format=lzma.FORMAT_ALONE).decompress(open(s3e_in, 'rb').read())
b = bytearray(raw)
co = 0x13d19
def p(a, *words):               # (old, new) pairs from address a on
    for i, (o, n) in enumerate(words):
        have = struct.unpack_from('<I', b, co + a + 4 * i)[0]
        assert o is None or have == o, (hex(a + 4 * i), hex(have), hex(o))
        struct.pack_into('<I', b, co + a + 4 * i, n)
br = lambda a, t: 0xEA000000 | (t - a - 8) >> 2 & 0xffffff
bl = lambda a, t: 0xEB000000 | (t - a - 8) >> 2 & 0xffffff
NOP = 0xE1A00000
mov_r0 = lambda op: 0xE3A00E00 | op >> 4    # r0 = op (0xE00..0xEF0)

# T: the import stub of s3eDebugOutputString. Two helpers go over a debug print.
T, FOCUS, ANGLE = 0x394, 0x41754, 0x41760
p(0x41750, (0xe59f10a0, br(0x41750, 0x41768)),
  (0xe3a02000, 0xe1a01005), (0xe28d0004, mov_r0(0xE10)), (bl(0x4175c, 0xa34), br(0x4175c, T)),      # FOCUS: r1 = r5
  (0xe28d0004, mov_r0(0xE30)), (bl(0x41764, 0x394), br(0x41764, T)))                                # ANGLE: r1 is set
p(0x17b59c, (0x1a000002, NOP))                                          # always create the menu key object
p(0xfc020, (bl(0xfc020, 0xd8aec), bl(0xfc020, FOCUS)), (0xe1100005, 0xe3500000))    # "highlight the default item now": ask the DLL
# icon bar, finger down while an item is highlighted (which the game stores as "pressed"): go on as if the
# finger slid there, so it picks the item under it, or none, and not the highlighted one
p(0xfc6dc, (0xe590083c, 0xe590c83c))                                    # state in ip, r0 is kept
p(0xfc6e4, (0xe3500001, 0xe35c0001))
p(0xfc6fc, (0x112fff1e, br(0xfc6fc, 0xfc448) & 0x0fffffff | 0x10000000))
p(0xcfd9c, (bl(0xcfd9c, 0x167b24), 0xe3a00000))                         # menus: menu key map
p(0xcfdb4, (bl(0xcfdb4, 0x167b24), 0xe3a00000))                         # race: full key map
for a, r in ((0x16d208, 5), (0x16de18, 4)):                             # touch filter: ask the DLL
    p(a, (0xe1801000 | r, 0xe1801080 | r << 16), (0xe0000000 | r, mov_r0(0xE40)),    # r1 = virtual | wanted << 1
      (0xe1c10000, bl(a + 8, T)), (0xe2200001, NOP))
p(0x16d21c, (bl(0x16d21c, 0xd1740), 0xe3a00001), (bl(0x16d220, 0x167b24), br(0x16d220, 0x16d208)))
p(0xcfdc0, (bl(0xcfdc0, 0x167b2c), 0xe3a00000))                         # race: full key map also with tilt
# steering: the game's tilt branch, for tilt and for the pad's stick; the DLL gives the angle
p(0x1154f8, (bl(0x1154f8, 0xd1740), mov_r0(0xE20)), (bl(0x1154fc, 0x167b2c), bl(0x1154fc, T)))
p(0x11551c, (bl(0x11551c, 0xd15c8), bl(0x11551c, ANGLE)))
p(0x115578, (0xe5950004, 0xe5951004), (bl(0x11557c, 0x16ced8), 0xe28d2008),     # r1 = settings, r2 = &angle
  (0xe59d1008, mov_r0(0xE50)), (bl(0x115584, 0x1901c0), bl(0x115584, T)))       # r0 = angle * sensitivity
for a in (0x111850, 0x122bf4):                                          # camera lean, shake to drift: only with tilt
    p(a, (bl(a, 0xd1740), mov_r0(0xE60)), (bl(a + 4, 0x167b2c), bl(a + 4, T)))

def pack(data):                 # the loader wants LZMA-alone with a 64 KB dictionary and no end mark
    with tempfile.TemporaryDirectory() as t:
        open(t + '/b', 'wb').write(data)
        subprocess.check_call(['7z', 'a', '-t7z', '-m0=LZMA:d=64k:lc=3:lp=0:pb=2:fb=273', '-mx=9', '-mhc=off', '-mf=off', t + '/z', t + '/b'], stdout=subprocess.DEVNULL)
        z = open(t + ('/z' if os.path.exists(t + '/z') else '/z.7z'), 'rb').read()
    n = struct.unpack_from('<Q', z, 12)[0]
    o = bytes.fromhex('5d00000100') + struct.pack('<Q', len(data)) + z[32:32 + n]
    D = lzma.LZMADecompressor(format=lzma.FORMAT_ALONE)
    assert D.decompress(o) == data and D.eof and not D.unused_data
    return o
open(out + '/NFSShift.s3e', 'wb').write(pack(bytes(b)))
open(out + '/s3e.bin', 'wb').write(b)
print('changed s3e bytes:', sum(x != y for x, y in zip(b, raw)))
