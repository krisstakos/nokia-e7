#!/usr/bin/env python3
"""Clear SHF_WRITE on named sections of an ELF32 little-endian object, in place.
objcopy can't change section flags without dropping the section's relocations.
usage: elf-readonly-section.py <object> <section>..."""
import struct
import sys

path, names = sys.argv[1], set(sys.argv[2:])
data = bytearray(open(path, 'rb').read())
assert data[:4] == b'\x7fELF' and data[4] == 1 and data[5] == 1, 'ELF32 LE only'
shoff, = struct.unpack_from('<I', data, 0x20)
shentsize, shnum, shstrndx = struct.unpack_from('<HHH', data, 0x2E)
stroff, = struct.unpack_from('<I', data, shoff + shstrndx * shentsize + 0x10)
done = set()
for i in range(shnum):
    sh = shoff + i * shentsize
    name_off, = struct.unpack_from('<I', data, sh)
    end = data.index(b'\0', stroff + name_off)
    name = data[stroff + name_off:end].decode()
    if name in names:
        flags, = struct.unpack_from('<I', data, sh + 8)
        struct.pack_into('<I', data, sh + 8, flags & ~1)
        done.add(name)
missing = names - done
if missing:
    sys.exit('%s: no section %s' % (path, ', '.join(sorted(missing))))
open(path, 'wb').write(data)
