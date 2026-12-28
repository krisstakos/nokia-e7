#!/usr/bin/env python3
"""Make the user's own copy of a game load the pad DLL.

patch.py ORIGINAL_EXE UNPACKED EXE_OUT DLLNAME DLLUID
UNPACKED: the same exe uncompressed, with the compression field (0x1c) set to 0.
Changes the name of one imported library and adds the LocalServices capability (Bluetooth). No game code,
except that GT Racing's main menu hides "Play more games!" (opens a web shop) as it already hides its GLLive button.
"""
import struct, sys
orig, src, dst, dll, uid = sys.argv[1:6]
d = bytearray(open(src, 'rb').read())
o = bytearray(open(orig, 'rb').read())
def crc(b):
    c = 0
    for x in b:
        c ^= x
        for _ in range(8): c = (c >> 1) ^ (0xEDB88320 if c & 1 else 0)
    return c
code = struct.unpack_from('<I', d, 0x64)[0]
def header_crc(d):
    h = bytearray(d[:code]); struct.pack_into('<I', h, 0x14, 0xc90fdaa2); return crc(h)
assert struct.unpack_from('<I', d, 0x1c)[0] == 0, 'compressed'
assert header_crc(o) == struct.unpack_from('<I', o, 0x14)[0], 'header checksum'
assert o[:0x1c] + bytes(4) + o[0x20:code] == d[:code], 'not the same exe'
old = b'remconinterfacebase{000a0000}[101f9067].dll\0'
new = ('%s{000a0000}[%08x].dll' % (dll, int(uid, 16))).encode()
assert d.count(old) == 1 and len(new) < len(old)
d = d.replace(old, new.ljust(len(old), b'\0'))
if dll == 'padgt':
    def at(a): return code + a - 0x8000
    def bl(a, to):
        o = (to - (a + 4)) >> 1
        return struct.pack('<HH', 0xf000 | (o >> 11) & 0x7ff, 0xf800 | o & 0x7ff)
    # SetPosition(movie, "MainMenu.btnMoreGames", 480, 308) -> SetVisible(movie, "MainMenu.btnMoreGames", 0)
    assert d[at(0x63d14):at(0x63d14) + 2] == b'\xf0\x22' and d[at(0x63d20):at(0x63d24)] == bl(0x63d20, 0x13a66c)
    d[at(0x63d14):at(0x63d14) + 2] = b'\x00\x22'
    d[at(0x63d20):at(0x63d24)] = bl(0x63d20, 0x13a658)
    # camera bank angle: atan2f(..) -> import 9 (PadOpenTargetL in nativepad.cpp), which returns 0 unless the phone's tilt steers
    def blx(a, to):
        o = (to - ((a + 4) & ~3)) >> 1
        return struct.pack('<HH', 0xf000 | (o >> 11) & 0x7ff, 0xe800 | o & 0x7ff)
    assert d[at(0x157c6):at(0x157ca)] == blx(0x157c6, 0x19e990) and d[at(0x89d8):at(0x89dc)] == blx(0x89d8, 0x19ed78)
    d[at(0x157c6):at(0x157ca)] = blx(0x157c6, 0x19ed78)
if dll == 'padrm':
    # the end of the game's only "is the finger in this area" function: return area->hit  ->  return import 9 (area)
    # (RmAsked in nativepad.cpp), which returns the same, and can note which areas are asked
    p = code + 0x972d4 - 0x8000
    assert d[p:p + 12] == bytes.fromhex('3b1f1b681b7a181cbd4680bd')
    o = (0x101b94 - ((0x972d8 + 4) & ~3)) >> 1
    d[p + 2:p + 8] = struct.pack('<HHH', 0x6818, 0xf000 | (o >> 11) & 0x7ff, 0xe800 | o & 0x7ff)     # ldr r0, [r3]; blx
if dll == 'padgf':
    # the last look-up before each picture is drawn: operator[](pictures, id) -> import 9 (GfDrawn in nativepad.cpp),
    # which returns the same and notes where the picture goes
    def bl(a, to):
        o = (to - (a + 4)) >> 1
        return struct.pack('<HH', 0xf000 | (o >> 11) & 0x7ff, 0xf800 | o & 0x7ff)
    def blx(a, to):
        o = (to - ((a + 4) & ~3)) >> 1
        return struct.pack('<HH', 0xf000 | (o >> 11) & 0x7ff, 0xe800 | o & 0x7ff)
    for a in (0x13b3e6, 0x13b602, 0x13b874, 0x13bc6c, 0x13c33c):
        p = code + a - 0x8000
        assert d[p:p + 4] == bl(a, 0x145504)
        d[p:p + 4] = blx(a, 0x153ab8)
caps = struct.unpack_from('<I', d, 0x88)[0]
struct.pack_into('<I', d, 0x88, caps | 1 << 14)        # ECapabilityLocalServices
struct.pack_into('<I', d, 0x14, header_crc(d))
open(dst, 'wb').write(d)
print(dll, 'caps %#x -> %#x' % (caps, caps | 1 << 14))
