#!/usr/bin/env python3
"""Link wrapper for the E7 exe (GoldenEye.pro QMAKE_LINK): runs the real
linker, then drops every dynamic relocation against an absolute symbol from
the output's .rel.dyn.

Why: the cart asset symbols (romassets_<r>_e7.s) and the DRAM symbols
(dram_syms.S) are absolute `.set` symbols (0x3xxxxxxx / 0x2xxxxxxx, inside the
window e7_mem.cpp reserves). Every pointer to one keeps an R_ARM_ABS32
relocation in .rel.dyn, which elf2e32 writes into the E32 image as a type-0
(KReservedRelocType) relocation. EKA2L1 ignores those; the phone's loader
refuses the exe: it never starts and no error is shown. ld has already
left only the addend in the word (elf2e32 fills it in from the relocation),
so the word gets symbol + addend here, and the relocation is removed: an
absolute address does not move with the image. (Marking the
symbols .hidden instead makes this ld segfault.)

usage: ld_noabs.py <ld> <ld args...>   (the output is the -o argument)
"""
import struct
import subprocess
import sys

SHT_REL = 9
SHN_ABS = 0xFFF1
R_ARM_ABS32 = 2
DT_NULL, DT_REL, DT_RELSZ = 0, 17, 18


def patch(path):
    with open(path, 'rb') as f:
        b = bytearray(f.read())
    if b[:4] != b'\x7fELF' or b[4] != 1 or b[5] != 1:
        sys.exit('ld_noabs: %s is not a 32-bit little-endian ELF' % path)
    shoff, = struct.unpack_from('<I', b, 0x20)
    shentsize, shnum = struct.unpack_from('<HH', b, 0x2E)

    def sh(i):
        return struct.unpack_from('<10I', b, shoff + i * shentsize)

    secs = [sh(i) for i in range(shnum)]
    names_off = secs[struct.unpack_from('<H', b, 0x32)[0]][4]

    def name(s):
        o = names_off + s[0]
        return bytes(b[o:b.index(0, o)]).decode()

    removed = 0
    for i, s in enumerate(secs):
        if s[1] != SHT_REL or name(s) != '.rel.dyn':
            continue
        off, size, link = s[4], s[5], s[6]
        symoff = secs[link][4]

        def word_at(vaddr):
            for t in secs:   # allocated PROGBITS (type 1) / INIT_ARRAY (14) etc.
                if t[2] & 2 and t[1] != 8 and t[3] <= vaddr and vaddr + 4 <= t[3] + t[5]:
                    return t[4] + vaddr - t[3]
            sys.exit('ld_noabs: relocation at %#x is in no loaded section' % vaddr)
        keep = []
        for o in range(off, off + size, 8):
            r_off, r_info = struct.unpack_from('<II', b, o)
            sym, typ = r_info >> 8, r_info & 0xFF
            if typ == R_ARM_ABS32 and sym:
                value, = struct.unpack_from('<I', b, symoff + sym * 16 + 4)
                shndx, = struct.unpack_from('<H', b, symoff + sym * 16 + 14)
                if shndx == SHN_ABS:
                    w = word_at(r_off)
                    addend, = struct.unpack_from('<I', b, w)
                    struct.pack_into('<I', b, w, (value + addend) & 0xFFFFFFFF)
                    removed += 1
                    continue
            keep.append((r_off, r_info))
        if not removed:
            return 0
        for k, (r_off, r_info) in enumerate(keep):
            struct.pack_into('<II', b, off + 8 * k, r_off, r_info)
        newsize = 8 * len(keep)
        b[off + newsize:off + size] = bytes(size - newsize)
        struct.pack_into('<I', b, shoff + i * shentsize + 20, newsize)
        # DT_RELSZ: elf2e32 reads the table through .dynamic
        for d in secs:
            if name(d) != '.dynamic':
                continue
            rel_at = None
            for o in range(d[4], d[4] + d[5], 8):
                tag, val = struct.unpack_from('<II', b, o)
                if tag == DT_NULL:
                    break
                if tag == DT_REL:
                    rel_at = val
            for o in range(d[4], d[4] + d[5], 8):
                tag, val = struct.unpack_from('<II', b, o)
                if tag == DT_NULL:
                    break
                if tag == DT_RELSZ:
                    if rel_at not in (off, s[3]):
                        sys.exit('ld_noabs: DT_REL does not point at .rel.dyn')
                    struct.pack_into('<II', b, o, tag, newsize)
    with open(path, 'wb') as f:
        f.write(b)
    return removed


def main():
    args = sys.argv[1:]
    rc = subprocess.call(args)
    if rc:
        sys.exit(rc)
    out = args[args.index('-o') + 1]
    n = patch(out)
    print('ld_noabs: removed %d relocation(s) against absolute symbols' % n)


if __name__ == '__main__':
    main()
