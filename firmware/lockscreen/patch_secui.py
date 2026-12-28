#!/usr/bin/env python3
"""Patch SecUi.dll (Belle Refresh 111.040.1511) to call secuistyle.dll.

usage: patch_secui.py SecUi_decompressed.dll SecUi_out.dll
(decompress the ROFS1 file first with firmware/tools/e32decomp.py)

- adds secuistyle.dll ordinals 1 (Attach) and 2 (Detach) to the import table, with two
  ARM import stubs appended to the code section;
- end of CCodeQueryDialog::PreLayoutDynInitL -> SecUiStyleAttach(this);
- start of CCodeQueryDialog::~CCodeQueryDialog -> SecUiStyleDetach(this);
- the hook code lives over CCodeQueryDialog::ShowWarningNoteL, which only runs on the
  Send (green) key; the E7 has none, and its single call is removed.
"""
import struct, sys

DLL_NAME = b'secuistyle{000a0000}[e1a570c8].dll'
CB = 0x8000                       # code base address
CAVE, CAVE_END, WARNCALL = 0x8a70, 0x8ada, 0x8bae
HOOK_INIT = 0x89c4                # movs r0,#1 ; str r0,[r5,#40]   (then pop {r3-r7,pc})
HOOK_DTOR = 0x87dc                # str r0,[r4,#0] ; adds r0,#255  (r4 = this, lr saved)

def patch(data):
    """stock SecUi.dll, uncompressed -> patched SecUi.dll, uncompressed"""
    d = bytearray(data)
    u32 = lambda o: struct.unpack_from('<I', d, o)[0]
    assert u32(8) == 0x100058ed and u32(0x1c) == 0, 'not an uncompressed SecUi.dll'
    # E32ImageHeader (V): 0x30 iCodeSize, 0x54 iDllRefTableCount, 0x60 iTextSize, 0x64 iCodeOffset,
    # 0x6c iImportOffset, 0x70 iCodeRelocOffset, 0x74 iDataRelocOffset
    CODESIZE, NREF, TEXTSIZE, CO = u32(0x30), u32(0x54), u32(0x60), u32(0x64)
    IMP, CREL, DREL = u32(0x6c), u32(0x70), u32(0x74)
    assert (CO, CODESIZE, TEXTSIZE, IMP, CREL, DREL, NREF) == (0x9c, 0x68c0, 0x68c0, 0x695c, 0x7768, 0, 0x16), \
        hex(CODESIZE)
    at = lambda a: CO + a - CB
    h16 = lambda a: struct.unpack_from('<H', d, at(a))[0]
    expect = {CAVE: 0xb57c, WARNCALL: 0xf7ff, WARNCALL + 2: 0xff5f,
              HOOK_INIT: 0x2001, HOOK_INIT + 2: 0x62a8, HOOK_INIT + 4: 0xbdf8,
              HOOK_DTOR - 6: 0xb5f1, HOOK_DTOR: 0x6020, HOOK_DTOR + 2: 0x30ff}
    for a, v in expect.items():
        assert h16(a) == v, f'unexpected code at {a:#x}: {h16(a):#06x} (different firmware?)'

    def bl(pc, target, x):
        """Thumb BL (x=False) or BLX to ARM (x=True)."""
        base = (pc + 4) & ~3 if x else pc + 4
        off = target - base
        assert -(1 << 22) <= off < (1 << 22) and not (x and target & 3)
        return struct.pack('<HH', 0xf000 | ((off >> 12) & 0x7ff), (0xe800 if x else 0xf800) | ((off >> 1) & 0x7ff))

    # ---- 1. new import stubs at the end of the code section --------------------------------
    STUB_ATTACH = CB + CODESIZE
    STUB_DETACH = STUB_ATTACH + 8
    stubs = struct.pack('<IIII', 0xe51ff004, 1, 0xe51ff004, 2)     # ldr pc,[pc,#-4] ; .word ordinal
    code = d[CO:CO + CODESIZE] + stubs
    newcodesize = CODESIZE + len(stubs)

    # ---- 2. hook code over ShowWarningNoteL --------------------------------------------------
    c = bytearray()
    ins = lambda *hw: c.extend(struct.pack('<%dH' % len(hw), *hw))
    cave_init = CAVE
    ins(0xb508)                                  # push {r3,lr}  (keeps 8-byte stack alignment)
    ins(0x2001, 0x62a8)                          # movs r0,#1 ; str r0,[r5,#40]   (replaced code)
    ins(0x0020)                                  # movs r0,r4  (this)
    c += bl(CAVE + len(c), STUB_ATTACH, True)    # SecUiStyleAttach(this)
    ins(0xbd08)                                  # pop {r3,pc}
    while len(c) % 4: ins(0x46c0)
    cave_dtor = CAVE + len(c)
    ins(0xb501)                                  # push {r0,lr}
    ins(0x0020)                                  # movs r0,r4
    c += bl(CAVE + len(c), STUB_DETACH, True)    # SecUiStyleDetach(this)
    ins(0xbc01)                                  # pop {r0}
    ins(0x6020, 0x30ff)                          # str r0,[r4,#0] ; adds r0,#255  (replaced code)
    ins(0xbd00)                                  # pop {pc}
    assert len(c) <= CAVE_END - CAVE
    c += b'\xc0\x46' * ((CAVE_END - CAVE - len(c)) // 2)
    o = CAVE - CB
    code[o:o + len(c)] = c
    put = lambda a, b: code.__setitem__(slice(a - CB, a - CB + len(b)), b)
    put(WARNCALL, b'\xc0\x46\xc0\x46')           # ShowWarningNoteL is gone
    put(HOOK_INIT, bl(HOOK_INIT, cave_init, False))
    put(HOOK_DTOR, bl(HOOK_DTOR, cave_dtor, False))

    # ---- 3. import section with the new block ------------------------------------------------
    imp = d[IMP:CREL]
    p = 4
    blocks = []
    for _ in range(NREF):
        noff, n = struct.unpack_from('<Ii', imp, p)
        name = bytes(imp[noff:imp.index(b'\0', noff)])
        blocks.append((name, list(struct.unpack_from('<%dI' % n, imp, p + 8))))
        p += 8 + 4 * n
    blocks.append((DLL_NAME, [STUB_ATTACH + 4 - CB, STUB_DETACH + 4 - CB]))
    hdr_len = 4 + sum(8 + 4 * len(i) for _, i in blocks)
    names = bytearray(); body = bytearray()
    for name, imps in blocks:
        body += struct.pack('<Ii', hdr_len + len(names), len(imps)) + struct.pack('<%dI' % len(imps), *imps)
        names += name + b'\0'
    newimp = bytearray(struct.pack('<I', 0) + body + names)
    while len(newimp) % 4: newimp += b'\0'
    struct.pack_into('<I', newimp, 0, len(newimp))

    # ---- 4. reassemble -----------------------------------------------------------------------
    reloc = d[CREL:]                       # code relocations (no data section), unchanged
    hdr = bytearray(d[:CO])
    newimpoff = CO + newcodesize
    struct.pack_into('<I', hdr, 0x30, newcodesize)           # iCodeSize
    struct.pack_into('<I', hdr, 0x60, newcodesize)           # iTextSize
    struct.pack_into('<I', hdr, 0x54, NREF + 1)              # iDllRefTableCount
    struct.pack_into('<I', hdr, 0x6c, newimpoff)             # iImportOffset
    struct.pack_into('<I', hdr, 0x70, newimpoff + len(newimp))   # iCodeRelocOffset
    struct.pack_into('<I', hdr, 0x14, 0xc90fdaa2)
    crc = 0
    for b in hdr:
        crc ^= b
        for _ in range(8): crc = (crc >> 1) ^ (0xEDB88320 if crc & 1 else 0)
    struct.pack_into('<I', hdr, 0x14, crc)
    return bytes(hdr + code + newimp + reloc)


if __name__ == '__main__':
    src, out = sys.argv[1], sys.argv[2]
    outb = patch(open(src, 'rb').read())
    open(out, 'wb').write(outb)
    print(f'wrote {out}: {len(outb)} bytes, import of {DLL_NAME.decode()} added')
