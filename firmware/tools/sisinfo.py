#!/usr/bin/env python3
"""Minimal SIS v9 inspector: package UID/name/vendor, signing certs, capabilities of contained EXE/DLLs.
usage: sisinfo.py file.sis"""
import sys, struct, zlib, re, subprocess, tempfile, os
d = open(sys.argv[1], 'rb').read()
u1, u2, u3 = struct.unpack_from('<III', d, 0)
print('uid1=%08x uid2=%08x uid3(package)=%08x' % (u1, u2, u3))
def field(buf, p):
    t, l = struct.unpack_from('<II', buf, p); p += 8
    if l & 0x80000000:
        l2 = struct.unpack_from('<I', buf, p)[0]; p += 4; l = (l & 0x7fffffff) | (l2 << 31)
    return t, l, p
# SISContents(type 13)
t, l, p = field(d, 16)
# iterate sub-fields of SISContents
end = p + l; blobs = []
while p < end:
    t2, l2, q = field(d, p)
    if t2 == 3:   # SISCompressed
        alg = struct.unpack_from('<I', d, q)[0]; unc = struct.unpack_from('<Q', d, q + 4)[0]
        raw = d[q + 12:q + l2]
        blobs.append(zlib.decompress(raw) if alg == 1 else raw)
    p = q + ((l2 + 3) & ~3)
ctrl = blobs[0] if blobs else b''
print('controller %d bytes; data blobs %d' % (len(ctrl), len(blobs) - 1))
names = re.findall(rb'(?:[\x20-\x7e]\x00){4,}', ctrl)
print('strings:', [n.decode('utf-16le') for n in names][:20])
# DER certs in controller
certs = [m.start() for m in re.finditer(rb'\x30\x82..\x30\x82', ctrl, re.S)]
seen = set()
for c in certs:
    ln = struct.unpack('>H', ctrl[c + 2:c + 4])[0] + 4
    der = ctrl[c:c + ln]
    with tempfile.NamedTemporaryFile(delete=False) as f: f.write(der)
    out = subprocess.run(['openssl', 'x509', '-inform', 'der', '-in', f.name, '-noout', '-subject', '-issuer', '-dates'], capture_output=True, text=True).stdout
    os.unlink(f.name)
    if out and out not in seen: seen.add(out); print('CERT:', out.strip().replace('\n', ' | '))
# E32 images inside data blobs: capabilities
for b in blobs[1:]:
    for m in re.finditer(rb'EPOC', b):
        h = m.start() - 16
        if h < 0: continue
        uid3 = struct.unpack_from('<I', b, h + 8)[0]
        try: caps = struct.unpack_from('<Q', b, h + 0x88)[0]
        except struct.error: continue
        print('  binary uid3=%08x caps=%016x' % (uid3, caps))
