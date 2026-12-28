#!/usr/bin/env python3
"""Patch autolock.exe (Belle Refresh 111.040.1511) so that locking the keys also locks the phone.

usage: patch_autolock.py autolock_decompressed.exe autolock_out.exe
(decompress the ROFS1 file first with firmware/tools/e32decomp.py)

Stock behaviour: the lock switch only turns the keyguard on; the device lock (lock code) comes
after the "Phone autolock period" of inactivity, so unlocking right after locking asks no code.

- adds secuistyle.dll ordinal 4 (SecUiStyleAutolockHook) to the import table, with an ARM import
  stub appended to the code section and the hook code (Thumb) after it;
- CAutoLockModel::NewL (0xa938) ends with ConstructL, CleanupStack::Pop() (blx at 0xa958) and
  returns r4 = the model; that blx becomes a BL to code that does the Pop and then calls
  SecUiStyleAutolockHook(model, address of CAutoLockModel::LockSystemL);
- secuistyle then watches the keyguard status and, when the keys get locked while the autolock
  period is set and the phone is not already locked, calls LockSystemL(model, EManualLocked),
  autolock's own manual lock (the same call its other manual-lock paths make).
The hook cannot leave (secuistyle traps everything), so the new code needs no unwind entries.
"""
import struct, sys

DLL_NAME = b'secuistyle{000a0000}[e1a570c8].dll'
CB = 0x8000                        # code base address
POP = 0x8328                       # import stub euser CleanupStack::Pop()
HOOK = 0xa958                      # blx Pop in CAutoLockModel::NewL ; movs r0,r4 ; pop {r4-r6,pc}
LOCK_SYSTEM = 0xa754               # CAutoLockModel::LockSystemL(TInt aAutolockState), Thumb
ORDINAL = 4


def patch(data):
    """stock autolock.exe, uncompressed -> patched autolock.exe, uncompressed"""
    d = bytearray(data)
    u32 = lambda o: struct.unpack_from('<I', d, o)[0]
    assert u32(8) == 0x100059b5 and u32(0x1c) == 0, 'not an uncompressed autolock.exe'
    CODESIZE, DATASIZE, NREF, TEXTSIZE = u32(0x30), u32(0x34), u32(0x54), u32(0x60)
    CO, DO, IMP, CREL, DREL = u32(0x64), u32(0x68), u32(0x6c), u32(0x70), u32(0x74)
    assert (CODESIZE, DATASIZE, TEXTSIZE, CO, DO, IMP, CREL, DREL) == \
        (0x4f24, 0x10, 0x4f24, 0x9c, 0x4fc0, 0x4fd0, 0x5e2c, 0), \
        'unexpected autolock.exe layout (different firmware?)'
    at = lambda a: CO + a - CB
    h16 = lambda a: struct.unpack_from('<H', d, at(a))[0]
    expect = {0xa938: 0xb570, 0xa93a: 0x0004, 0xa93c: 0x000d, 0xa93e: 0x201c,   # NewL prologue
              0xa950: 0x0029, 0xa952: 0x0020, 0xa954: 0xf7ff, 0xa956: 0xffce,   # ConstructL
              0xa958: 0xf7fd, 0xa95a: 0xece6,                                   # blx Pop
              0xa95c: 0x0020, 0xa95e: 0xbd70,                                   # movs r0,r4 ; pop
              0xa754: 0xb5f0, 0xa756: 0x0004, 0xa758: 0x000e,                   # LockSystemL
              0xa724: 0xb570, 0xa742: 0xf7fd}                                   # SetLockedL
    for a, v in expect.items():
        assert h16(a) == v, f'unexpected code at {a:#x}: {h16(a):#06x} (different firmware?)'
    assert u32(at(POP)) == 0xe51ff004

    def bl(pc, target, x):
        """Thumb BL (x=False) or BLX to ARM (x=True)."""
        base = (pc + 4) & ~3 if x else pc + 4
        off = target - base
        assert -(1 << 22) <= off < (1 << 22) and not (x and target & 3)
        return struct.pack('<HH', 0xf000 | ((off >> 12) & 0x7ff), (0xe800 if x else 0xf800) | ((off >> 1) & 0x7ff))

    # ---- 1. import stub, then the hook code, at the end of the code section ----------------
    STUB = CB + CODESIZE
    c = bytearray(struct.pack('<II', 0xe51ff004, ORDINAL))   # ldr pc,[pc,#-4] ; .word ordinal
    ins = lambda *hw: c.extend(struct.pack('<%dH' % len(hw), *hw))
    pc = lambda: STUB + len(c)
    cave = pc()
    ins(0xb508)                                  # push {r3,lr}   (8-byte stack alignment)
    c += bl(pc(), POP, True)                     # CleanupStack::Pop()   (replaced code)
    ins(0x0020)                                  # movs r0,r4   (the model)
    anchor = pc() + 4                            # value of pc read by the next instruction
    ins(0x4679)                                  # mov r1,pc
    lit_ins = pc()
    ins(0)                                       # ldr r2,[pc,#k]   (filled in below)
    ins(0x1a89)                                  # subs r1,r1,r2  -> LockSystemL | 1 (relocated)
    c += bl(pc(), STUB, True)                    # SecUiStyleAutolockHook(model, LockSystemL)
    ins(0xbd08)                                  # pop {r3,pc}
    while len(c) % 4: ins(0x46c0)
    lit = pc()
    c += struct.pack('<I', anchor - (LOCK_SYSTEM | 1))
    k = lit - ((lit_ins + 4) & ~3)
    assert 0 <= k < 1024 and k % 4 == 0
    struct.pack_into('<H', c, lit_ins - STUB, 0x4a00 | (k // 4))
    code = d[CO:CO + CODESIZE] + c
    newcodesize = len(code)
    code[HOOK - CB:HOOK - CB + 4] = bl(HOOK, cave, False)

    # ---- 2. import section with the new block ------------------------------------------------
    imp = d[IMP:CREL]
    p = 4
    blocks = []
    for _ in range(NREF):
        noff, n = struct.unpack_from('<Ii', imp, p)
        name = bytes(imp[noff:imp.index(b'\0', noff)])
        blocks.append((name, list(struct.unpack_from('<%dI' % n, imp, p + 8))))
        p += 8 + 4 * n
    blocks.append((DLL_NAME, [STUB + 4 - CB]))
    hdr_len = 4 + sum(8 + 4 * len(i) for _, i in blocks)
    names = bytearray(); body = bytearray()
    for name, imps in blocks:
        body += struct.pack('<Ii', hdr_len + len(names), len(imps)) + struct.pack('<%dI' % len(imps), *imps)
        names += name + b'\0'
    newimp = bytearray(struct.pack('<I', 0) + body + names)
    while len(newimp) % 4: newimp += b'\0'
    struct.pack_into('<I', newimp, 0, len(newimp))

    # ---- 3. reassemble: header, code, data, imports, code relocations -----------------------
    datasec = d[DO:DO + DATASIZE]
    reloc = d[CREL:]                       # code relocations (no data relocations), unchanged
    hdr = bytearray(d[:CO])
    newdo = CO + newcodesize
    newimpoff = newdo + DATASIZE
    struct.pack_into('<I', hdr, 0x30, newcodesize)           # iCodeSize
    struct.pack_into('<I', hdr, 0x60, newcodesize)           # iTextSize
    struct.pack_into('<I', hdr, 0x54, NREF + 1)              # iDllRefTableCount
    struct.pack_into('<I', hdr, 0x68, newdo)                 # iDataOffset
    struct.pack_into('<I', hdr, 0x6c, newimpoff)             # iImportOffset
    struct.pack_into('<I', hdr, 0x70, newimpoff + len(newimp))   # iCodeRelocOffset
    struct.pack_into('<I', hdr, 0x14, 0xc90fdaa2)
    crc = 0
    for b in hdr:
        crc ^= b
        for _ in range(8): crc = (crc >> 1) ^ (0xEDB88320 if crc & 1 else 0)
    struct.pack_into('<I', hdr, 0x14, crc)
    return bytes(hdr + code + datasec + newimp + reloc)


if __name__ == '__main__':
    src, out = sys.argv[1], sys.argv[2]
    outb = patch(open(src, 'rb').read())
    open(out, 'wb').write(outb)
    print(f'wrote {out}: {len(outb)} bytes, import of {DLL_NAME.decode()} added')
