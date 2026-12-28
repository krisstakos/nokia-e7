#!/usr/bin/env python3
"""List imports of an *uncompressed* E32 image (run e32decomp.py first).
usage: e32imports.py image [dllname=file.def ...]   .def files map ordinals to names"""
import sys, struct, re
img = open(sys.argv[1], 'rb').read()
defs = {}
for a in sys.argv[2:]:
    k, f = a.split('=', 1); m = {}
    for line in open(f, errors='replace'):
        r = re.match(r'\s*(\S+)\s+@\s*(\d+)', line)
        if r: m[int(r.group(2))] = r.group(1)
    defs[k.lower()] = m
code_off, data_off, imp_off = struct.unpack_from('<III', img, 0x64)
dllrefs = struct.unpack_from('<I', img, 0x54)[0]
flags = struct.unpack_from('<I', img, 0x2c)[0]
p = imp_off + 4
for _ in range(dllrefs):
    name_off, n = struct.unpack_from('<Ii', img, p); p += 8
    name = img[imp_off + name_off:].split(b'\0')[0].decode()
    ords = []
    for i in range(n):
        v = struct.unpack_from('<I', img, p)[0]; p += 4
        word = struct.unpack_from('<I', img, code_off + v)[0]   # ELF import fmt: offset into code
        ords.append(word & 0xffff)
    base = name.split('{')[0].lower()
    print('%s (%d)' % (name, n))
    for o in sorted(set(ords)):
        print('   %4d %s' % (o, defs.get(base, {}).get(o, '')))
