#!/usr/bin/env python3
"""Make an auto-accepting SecUi.dll: mkpatch.py decompressed_SecUi.dll out.dll CODELEN"""
import struct, sys
src, out, n = sys.argv[1], sys.argv[2], int(sys.argv[3])
assert 1 <= n <= 255
CO, CB = 0x9c, 0x8000
CAVE, CAVE_END, HOOK, WARNCALL = 0x8a70, 0x8ada, 0x8bd4, 0x8bae
d = bytearray(open(src, 'rb').read())
assert struct.unpack_from('<I', d, 8)[0] == 0x100058ed and struct.unpack_from('<I', d, 0x1c)[0] == 0
def at(a): return CO + a - CB
def h(a): return struct.unpack_from('<H', d, at(a))[0]
# sanity: the bytes we expect from 111.040.1511
expect = {CAVE: 0xb57c, HOOK: 0xf7ff, HOOK+2: 0xeb28, HOOK+4: 0xbd10, WARNCALL: 0xf7ff, WARNCALL+2: 0xff5f, 0x8bc2: 0x2a02}
for a, v in expect.items():
    assert h(a) == v, f'unexpected code at {a:#x}: {h(a):#06x}'
def bl(pc, target, x):
    """Thumb BL (x=False, to Thumb) or BLX (x=True, to ARM import stub)."""
    base = (pc + 4) & ~3 if x else pc + 4
    off = target - base
    assert -(1 << 22) <= off < (1 << 22) and not (x and target & 3)
    return struct.pack('<HH', 0xf000 | ((off >> 12) & 0x7ff), (0xe800 if x else 0xf800) | ((off >> 1) & 0x7ff))
BASE_HANDLER, GET_TEXT_LENGTH, TRY_EXIT = 0x8228, 0x81f0, 0x8178   # avkon@800, avkon@3096, eikdlg@108
c = bytearray()
def ins(*hw): c.extend(struct.pack('<%dH' % len(hw), *hw))
ins(0xb570)                      # push {r4,r5,r6,lr}
ins(0x0004, 0x000d)              # movs r4,r0 ; movs r5,r1
c += bl(CAVE + len(c), BASE_HANDLER, True)       # CAknQueryDialog::HandleQueryEditorStateEventL
ins(0x0006, 0x2d00)              # movs r6,r0 ; cmp r5,#0
beq1 = len(c); ins(0xd000)       # beq done (patched below)
ins(0x0028)                      # movs r0,r5
c += bl(CAVE + len(c), GET_TEXT_LENGTH, True)    # CAknQueryControl::GetTextLength
ins(0x2800 | n)                  # cmp r0,#n
bne1 = len(c); ins(0xd100)       # bne done
ins(0x0020, 0x2101, 0x43c9)      # movs r0,r4 ; movs r1,#1 ; mvns r1,r1  (-2 = EAknSoftkeyOk)
c += bl(CAVE + len(c), TRY_EXIT, True)           # CEikDialog::TryExitL
done = len(c)
ins(0x0030, 0xbd70)              # movs r0,r6 ; pop {r4,r5,r6,pc}
for p in (beq1, bne1):
    imm = (done - (p + 4)) // 2; assert 0 <= imm < 128
    c[p] = imm
code = bytes(c)
assert len(code) <= CAVE_END - CAVE, len(code)
code += b'\xc0\x46' * ((CAVE_END - CAVE - len(code)) // 2)          # pad with nop (mov r8,r8)
d[at(CAVE):at(CAVE_END)] = code
# ShowWarningNoteL call -> nops (the routine is gone)
d[at(WARNCALL):at(WARNCALL)+4] = b'\xc0\x46\xc0\x46'
# hook: blx CAknQueryDialog::HandleQueryEditorStateEventL -> bl cave
off = CAVE - (HOOK + 4)
hi = 0xf000 | ((off >> 12) & 0x7ff); lo = 0xf800 | ((off >> 1) & 0x7ff)
struct.pack_into('<HH', d, at(HOOK), hi, lo)
# header CRC: CRC-32 (reflected, init 0, no xorout) of the 0x9c-byte header with the field set to 0xc90fdaa2
hdr = bytearray(d[:CO]); struct.pack_into('<I', hdr, 0x14, 0xc90fdaa2)
c = 0
for b in hdr:
    c ^= b
    for _ in range(8): c = (c >> 1) ^ (0xEDB88320 if c & 1 else 0)
struct.pack_into('<I', d, 0x14, c)
open(out, 'wb').write(d)
print(f'wrote {out}: auto-accept at {n} characters')
