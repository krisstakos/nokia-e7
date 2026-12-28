#!/usr/bin/env python3
"""Patch SCPClient.dll (Belle Refresh 111.040.1511) to call secuistyle.dll.

usage: patch_scpclient.py SCPClient_decompressed.dll SCPClient_out.dll
(decompress the ROFS1 file first with firmware/tools/e32decomp.py)

SCPClient's CSCPQueryDialog asks the lock code for Settings (Phone and SIM card -> Lock code,
autolock period) and the code change. It is a CAknTextQueryDialog of its own, not SecUi's.

- adds secuistyle.dll ordinals 3 (AttachScp), 2 (Detach) and 5 (VerifyHook) to the import table, with ARM
  import stubs appended to the code section, then the hook code (Thumb) after them;
- both exits of CSCPQueryDialog::PreLayoutDynInitL end with CleanupStack::PopAndDestroy()
  (blx at 0xa332 and 0xa360) and then branch to the shared epilogue; each blx becomes a BL to
  code that does the PopAndDestroy and then calls SecUiStyleAttachScp(this) (r4 = this);
- start of CSCPQueryDialog::~CSCPQueryDialog (0x9dc6: movs r4,r0 ; movs r5,r4) -> BL to code
  that calls SecUiStyleDetach(this) and then does the two moves.
- RSCPClient's code query (0x91fa, behind export 3: device lock and Settings) joins at 0x9536 with
  SCPServer's answer at [sp,#600] and the typed code, a TPtr, at sp+568; the two instructions
  there become a BL to code that does  result = SecUiStyleVerifyHook(result, &code)  (ordinal 5).
None of the hooks can leave (secuistyle traps everything), so the new code needs no unwind entries.
"""
import struct, sys

DLL_NAME = b'secuistyle{000a0000}[e1a570c8].dll'
CB = 0x8000                        # code base address
POP_AND_DESTROY = 0x8080           # import stub euser CleanupStack::PopAndDestroy()
HOOK_INIT = (0xa332, 0xa360)       # blx PopAndDestroy, then b.n 0xa07e (add sp,#44 ; pop {r4-r7,pc})
HOOK_VERIFY = 0x9536               # ldr r0,[sp,#556] ; lsls r0,r0,#4
HOOK_DTOR = 0x9dc6                 # movs r4,r0 ; movs r5,r4   (after push {r3-r7,lr})


def patch(data):
    """stock SCPClient.dll, uncompressed -> patched SCPClient.dll, uncompressed"""
    d = bytearray(data)
    u32 = lambda o: struct.unpack_from('<I', d, o)[0]
    assert u32(8) == 0x10207837 and u32(0x1c) == 0, 'not an uncompressed SCPClient.dll'
    CODESIZE, NREF, TEXTSIZE, CO = u32(0x30), u32(0x54), u32(0x60), u32(0x64)
    IMP, CREL, DREL = u32(0x6c), u32(0x70), u32(0x74)
    assert (CODESIZE, TEXTSIZE, IMP, CREL, DREL) == (0x4408, 0x4408, CO + 0x4408, 0x4d20, 0), \
        'unexpected SCPClient.dll layout (different firmware?)'
    at = lambda a: CO + a - CB
    h16 = lambda a: struct.unpack_from('<H', d, at(a))[0]
    expect = {0xa332: 0xf7fd, 0xa334: 0xeea6, 0xa336: 0xe6a2,       # blx 0x8080 ; b.n 0xa07e
              0xa360: 0xf7fd, 0xa362: 0xee8e, 0xa364: 0xe68b,       # blx 0x8080 ; b.n 0xa07e
              0xa07e: 0xb00b, 0xa080: 0xbdf0,                       # add sp,#44 ; pop {r4-r7,pc}
              0xa0fe: 0xb5f0, 0xa100: 0x0004, 0xa102: 0xb08b,       # PreLayoutDynInitL prologue
              0x9dc4: 0xb5f8, 0x9dc6: 0x0004, 0x9dc8: 0x0025,       # destructor prologue
              0x91fa: 0xb5ff, 0x91fc: 0xb0ff, 0x9202: 0xb098,       # code query: frame of 604 + 36 bytes
              0x9536: 0x988b, 0x9538: 0x0100, 0x953a: 0x0900,       # ldr r0,[sp,#556] ; lsls ; lsrs
              0x95d4: 0x9896,                                       # ldr r0,[sp,#600]   (the result)
              0x9dca: 0x48bf, 0x9dcc: 0x6020}
    for a, v in expect.items():
        assert h16(a) == v, f'unexpected code at {a:#x}: {h16(a):#06x} (different firmware?)'
    assert u32(at(POP_AND_DESTROY)) == 0xe51ff004

    def bl(pc, target, x):
        """Thumb BL (x=False) or BLX to ARM (x=True)."""
        base = (pc + 4) & ~3 if x else pc + 4
        off = target - base
        assert -(1 << 22) <= off < (1 << 22) and not (x and target & 3)
        return struct.pack('<HH', 0xf000 | ((off >> 12) & 0x7ff), (0xe800 if x else 0xf800) | ((off >> 1) & 0x7ff))

    # ---- 1. import stubs, then the hook code, at the end of the code section ---------------
    STUB_ATTACH = CB + CODESIZE
    STUB_DETACH = STUB_ATTACH + 8
    c = bytearray(struct.pack('<IIII', 0xe51ff004, 3, 0xe51ff004, 2))   # ldr pc,[pc,#-4] ; .word ordinal
    ins = lambda *hw: c.extend(struct.pack('<%dH' % len(hw), *hw))
    pc = lambda: STUB_ATTACH + len(c)
    cave_init = pc()
    ins(0xb508)                                  # push {r3,lr}   (8-byte stack alignment)
    c += bl(pc(), POP_AND_DESTROY, True)         # CleanupStack::PopAndDestroy()   (replaced code)
    ins(0x0020)                                  # movs r0,r4  (this)
    c += bl(pc(), STUB_ATTACH, True)             # SecUiStyleAttachScp(this)
    ins(0xbd08)                                  # pop {r3,pc}
    cave_dtor = pc()
    ins(0xb501)                                  # push {r0,lr}
    c += bl(pc(), STUB_DETACH, True)             # SecUiStyleDetach(this)   (r0 = this)
    ins(0xbc01)                                  # pop {r0}
    ins(0x0004, 0x0025)                          # movs r4,r0 ; movs r5,r4   (replaced code)
    ins(0xbd00)                                  # pop {pc}
    while len(c) % 4: ins(0x46c0)
    STUB_VERIFY = pc()
    c += struct.pack('<II', 0xe51ff004, 5)
    cave_verify = pc()
    ins(0xb508)                                  # push {r3,lr}   (sp offsets below are + 8)
    ins(0x9800 | (600 + 8) // 4)                 # ldr r0,[sp,#608]   (result)
    ins(0xa900 | (568 + 8) // 4)                 # add r1,sp,#576     (the typed code)
    c += bl(pc(), STUB_VERIFY, True)             # SecUiStyleVerifyHook(result, &code)
    ins(0x9000 | (600 + 8) // 4)                 # str r0,[sp,#608]
    ins(0x9800 | (556 + 8) // 4, 0x0100)         # ldr r0,[sp,#564] ; lsls r0,r0,#4   (replaced code)
    ins(0xbd08)                                  # pop {r3,pc}
    while len(c) % 4: ins(0x46c0)
    code = d[CO:CO + CODESIZE] + c
    newcodesize = len(code)
    put = lambda a, b: code.__setitem__(slice(a - CB, a - CB + len(b)), b)
    for h in HOOK_INIT:
        put(h, bl(h, cave_init, False))
    put(HOOK_DTOR, bl(HOOK_DTOR, cave_dtor, False))
    put(HOOK_VERIFY, bl(HOOK_VERIFY, cave_verify, False))

    # ---- 2. import section with the new block ------------------------------------------------
    imp = d[IMP:CREL]
    p = 4
    blocks = []
    for _ in range(NREF):
        noff, n = struct.unpack_from('<Ii', imp, p)
        name = bytes(imp[noff:imp.index(b'\0', noff)])
        blocks.append((name, list(struct.unpack_from('<%dI' % n, imp, p + 8))))
        p += 8 + 4 * n
    blocks.append((DLL_NAME, [STUB_ATTACH + 4 - CB, STUB_DETACH + 4 - CB, STUB_VERIFY + 4 - CB]))
    hdr_len = 4 + sum(8 + 4 * len(i) for _, i in blocks)
    names = bytearray(); body = bytearray()
    for name, imps in blocks:
        body += struct.pack('<Ii', hdr_len + len(names), len(imps)) + struct.pack('<%dI' % len(imps), *imps)
        names += name + b'\0'
    newimp = bytearray(struct.pack('<I', 0) + body + names)
    while len(newimp) % 4: newimp += b'\0'
    struct.pack_into('<I', newimp, 0, len(newimp))

    # ---- 3. reassemble -----------------------------------------------------------------------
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
