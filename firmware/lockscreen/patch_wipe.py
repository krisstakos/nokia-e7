#!/usr/bin/env python3
"""Patch rlock.exe and gssimsecplugin.dll (Belle Refresh 111.040.1511) to call secuistyle.dll.
Only used with the editor's "wipe" option on.

usage: patch_wipe.py rlock|simsec decompressed_in out
(decompress the ROFS1 file first with firmware/tools/e32decomp.py)

rlock.exe is the stock "Remote phone locking": it watches the Inbox and locks the phone when an SMS of at
most 20 characters has the hash of the user's phrase. r4 = CRemoteLock in all of these places.
- 0x8550, after the settings are read (the on/off state is at +64): SecUiStyleSmsArm (ordinal 8) turns
  off (0) into 2 = "watch the Inbox, but only for the remote wipe message";
- the two calls of CRLockSettings' hash check on a new SMS (0x927e, 0x937e): SecUiStyleSmsHook (ordinal 9)
  sees the text first; 0 = the answer is "no match", else the stock check runs (a tail call, so a leave in
  it unwinds as before). The third call (0x8f66, the body) only follows a match, so it stays as it is;
- 0x94de: the lock on a security event asked for state != 0, now for state != 2 (state 0 is not watched).

gssimsecplugin.dll is the page Settings > ... > Phone and SIM card.
- 0x9366, the list's item array was just created: SecUiStyleGsRows (ordinal 6) adds our rows;
- 0x8946, an item was chosen: SecUiStyleGsSelect (ordinal 7); the stock switch ignores our item ids.
None of the hooks can leave (secuistyle traps everything), so the new code needs no unwind entries.
"""
import struct, sys

DLL_NAME = b'secuistyle{000a0000}[e1a570c8].dll'
CB = 0x8000                        # code base address


class Image:
    """an uncompressed E32 image without a data section, whose code section gets a tail"""
    def __init__(self, data, uid3, codesize, expect):
        self.d = d = bytearray(data)
        u32 = lambda o: struct.unpack_from('<I', d, o)[0]
        assert u32(8) == uid3 and u32(0x1c) == 0, 'not the expected uncompressed file'
        self.size, self.nref, self.co = u32(0x30), u32(0x54), u32(0x64)
        self.imp, self.crel = u32(0x6c), u32(0x70)
        assert (self.size, u32(0x60), u32(0x34), u32(0x74)) == (codesize, codesize, 0, 0) and \
            self.imp == self.co + codesize, 'unexpected layout (different firmware?)'
        for a, v in expect.items():
            h = struct.unpack_from('<H', d, self.co + a - CB)[0]
            assert h == v, f'unexpected code at {a:#x}: {h:#06x} (different firmware?)'
        self.c, self.stubs, self.puts = bytearray(), [], []

    def pc(self): return CB + self.size + len(self.c)
    def ins(self, *hw): self.c += struct.pack('<%dH' % len(hw), *hw)

    def align(self):
        while len(self.c) % 4: self.ins(0x46c0)

    def stub(self, ordinal):
        """ARM import stub: ldr pc,[pc,#-4] ; .word ordinal"""
        self.align()
        a = self.pc()
        self.stubs.append(a + 4 - CB)
        self.c += struct.pack('<II', 0xe51ff004, ordinal)
        return a

    @staticmethod
    def bl(pc, target, arm):
        base = (pc + 4) & ~3 if arm else pc + 4
        off = target - base
        assert -(1 << 22) <= off < (1 << 22) and not (arm and target & 3)
        return struct.pack('<HH', 0xf000 | ((off >> 12) & 0x7ff), (0xe800 if arm else 0xf800) | ((off >> 1) & 0x7ff))

    def call(self, target): self.c += self.bl(self.pc(), target, True)
    def hook(self, at, cave): self.puts.append((at, self.bl(at, cave, False)))

    def build(self):
        d, co = self.d, self.co
        self.align()
        code = d[co:co + self.size] + self.c
        for a, b in self.puts: code[a - CB:a - CB + len(b)] = b
        imp, p, blocks = d[self.imp:self.crel], 4, []
        for _ in range(self.nref):
            noff, n = struct.unpack_from('<Ii', imp, p)
            blocks.append((bytes(imp[noff:imp.index(b'\0', noff)]), struct.unpack_from('<%dI' % n, imp, p + 8)))
            p += 8 + 4 * n
        blocks.append((DLL_NAME, self.stubs))
        hdr_len = 4 + sum(8 + 4 * len(i) for _, i in blocks)
        names, body = bytearray(), bytearray()
        for name, imps in blocks:
            body += struct.pack('<Ii', hdr_len + len(names), len(imps)) + struct.pack('<%dI' % len(imps), *imps)
            names += name + b'\0'
        new = bytearray(4) + body + names
        while len(new) % 4: new += b'\0'
        struct.pack_into('<I', new, 0, len(new))
        hdr = bytearray(d[:co])
        for o, v in ((0x30, len(code)), (0x60, len(code)), (0x54, self.nref + 1), (0x6c, co + len(code)),
                     (0x70, co + len(code) + len(new)), (0x14, 0xc90fdaa2)):
            struct.pack_into('<I', hdr, o, v)
        crc = 0
        for b in hdr:
            crc ^= b
            for _ in range(8): crc = (crc >> 1) ^ (0xEDB88320 if crc & 1 else 0)
        struct.pack_into('<I', hdr, 0x14, crc)
        return bytes(hdr + code + new + d[self.crel:])       # code relocations unchanged


def patch_rlock(data):
    """stock rlock.exe, uncompressed -> patched"""
    CHECK, LITERAL = 0x83f8, 0x88dc        # stub rlocksettings@12 ; the literal that 0x8552 loads
    x = Image(data, 0x101fb653, 0x1d1c, {
        0x854c: 0xf7ff, 0x8550: 0x6c20, 0x8552: 0x4de2, 0x8554: 0x2800,    # ldr r0,[r4,#64] ; ldr r5,=.. ; cmp r0,#0
        0x927e: 0xf7ff, 0x9280: 0xe8bc, 0x937e: 0xf7ff, 0x9380: 0xe83c,
        0x94dc: 0x6c20, 0x94de: 0x2800, 0x94e0: 0xd005, CHECK: 0xf004, CHECK + 2: 0xe51f})
    arm, match = x.stub(8), x.stub(9)
    cave = x.pc()
    x.ins(0xb508, 0x6c20)                  # push {r3,lr} ; ldr r0,[r4,#64]
    x.call(arm)                            # SecUiStyleSmsArm(state) -> state
    x.ins(0x6420)                          # str r0,[r4,#64]
    anchor = x.pc() + 4
    x.ins(0x4679)                          # mov r1,pc
    at = len(x.c)
    k_pc = (x.pc() + 4) & ~3
    x.ins(0, 0x1a89, 0x680d, 0xbd08)       # ldr r2,[pc,#k] ; subs r1,r1,r2 ; ldr r5,[r1] ; pop {r3,pc}
    x.align()
    struct.pack_into('<H', x.c, at, 0x4a00 | (x.pc() - k_pc) // 4)
    x.c += struct.pack('<I', anchor - LITERAL)
    x.hook(0x8550, cave)

    cave = x.pc()
    x.ins(0xb507, 0x6c20)                  # push {r0-r2,lr} ; ldr r0,[r4,#64]   (r1 = the text)
    x.call(match)                          # SecUiStyleSmsHook(state, &text)
    x.ins(0x2800)                          # cmp r0,#0
    skip = len(x.c)
    x.ins(0, 0xbc0f, 0x469e)               # beq no ; pop {r0-r3} ; mov lr,r3
    x.align()
    x.ins(0x4778, 0x46c0)                  # bx pc ; nop      -> ARM
    x.c += struct.pack('<I', 0xea000000 | (((CHECK - (x.pc() + 8)) >> 2) & 0xffffff))    # b stub
    struct.pack_into('<H', x.c, skip, 0xd000 | ((len(x.c) - skip - 4) // 2))
    x.ins(0x2000, 0xb003, 0xbd00)          # no: movs r0,#0 ; add sp,#12 ; pop {pc}
    for a in (0x927e, 0x937e): x.hook(a, cave)
    x.puts.append((0x94de, struct.pack('<H', 0x2802)))     # cmp r0,#2
    return x.build()


def patch_simsec(data):
    """stock gssimsecplugin.dll, uncompressed -> patched"""
    x = Image(data, 0x10207438, 0x1ef4, {
        0x9366: 0x66e0, 0x9368: 0x6b60, 0x936a: 0xe005,                    # str r0,[r4,#108] ; ldr r0,[r4,#52]
        0x893e: 0x0007, 0x8940: 0x6e80, 0x8946: 0x0006, 0x8948: 0x2052})   # movs r6,r0 ; movs r0,#82
    rows, select = x.stub(6), x.stub(7)
    cave = x.pc()
    x.ins(0xb508, 0x66e0)                  # push {r3,lr} ; str r0,[r4,#108]
    x.call(rows)                           # SecUiStyleGsRows(array)
    x.ins(0x6b60, 0xbd08)                  # ldr r0,[r4,#52] ; pop {r3,pc}
    x.hook(0x9366, cave)
    cave = x.pc()
    x.ins(0xb508, 0x0006, 0x6eb9)          # push {r3,lr} ; movs r6,r0 ; ldr r1,[r7,#104]
    x.call(select)                         # SecUiStyleGsSelect(id, container)
    x.ins(0x2052, 0xbd08)                  # movs r0,#82 ; pop {r3,pc}
    x.hook(0x8946, cave)
    return x.build()


if __name__ == '__main__':
    with open(sys.argv[2], 'rb') as f: out = {'rlock': patch_rlock, 'simsec': patch_simsec}[sys.argv[1]](f.read())
    with open(sys.argv[3], 'wb') as f: f.write(out)
    print(f'wrote {sys.argv[3]}: {len(out)} bytes')
