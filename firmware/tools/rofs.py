# Symbian ROFS lister/extractor. usage: rofs.py image.bin base_offset out.tsv [extract_dir]
import sys, struct, hashlib, os
img, base, out = sys.argv[1], int(sys.argv[2],0), sys.argv[3]
ext = sys.argv[4] if len(sys.argv)>4 else None
f = open(img,'rb'); f.seek(base); b = f.read(0x8000000)
assert b[:4]==b'ROFS', b[:4]
hs, _, ver, dto, dts, feo, fes = struct.unpack_from('<BBHIIII', b, 4)
imgsize = struct.unpack_from('<I', b, 0x24)[0]
print('ROFS ver %x dirtree %x+%x files %x+%x imagesize %d' % (ver,dto,dts,feo,fes,imgsize))
def entries(off, size):
    end = off+size
    while off < end:
        ss = struct.unpack_from('<H', b, off)[0]
        if ss == 0: break
        uids = b[off+2:off+18]
        nameoff, att, fsize, faddr, attx, nlen = struct.unpack_from('<BBIIBB', b, off+18)
        name = b[off+30:off+30+2*nlen].decode('utf-16le')
        yield name, att, fsize, faddr, uids
        off += (ss+3)&~3
rows=[]
def walk(doff, path):
    ss, pad, first, fba, fbs = struct.unpack_from('<HBBII', b, doff)
    for name, att, fsize, faddr, uids in entries(doff+first, ss-first):
        walk(faddr, path+name+'/')          # subdir
    if fbs:
        for name, att, fsize, faddr, uids in entries(fba, fbs):
            data = b[faddr:faddr+fsize]
            p = path+name
            rows.append((p, fsize, hashlib.md5(data).hexdigest(), uids[:12].hex()))
            if ext:
                q = os.path.join(ext, p.lstrip('/'))
                os.makedirs(os.path.dirname(q), exist_ok=True)
                open(q,'wb').write(data)
walk(dto, '/')
with open(out,'w') as o:
    for r in sorted(rows, key=lambda r:r[0].lower()): o.write('%s\t%d\t%s\t%s\n' % r)
print(len(rows),'files', sum(r[1] for r in rows)//1024,'KB')
