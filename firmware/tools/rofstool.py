#!/usr/bin/env python3
"""Symbian ROFS (v2.0) unpack / pack, layout-preserving.

  rofstool.py unpack <image.bin> <outdir> [--offset N]
      writes <outdir>/files/...  (file contents)
             <outdir>/manifest.json (layout: directory order, entry order, attributes, hidden files)
  rofstool.py pack <outdir> <image.bin>
      rebuilds the image from manifest.json + files/
  rofstool.py hide <outdir> <rom/path> [...]
      adds a hidden (deletion) entry, masking that file in lower ROFS layers (e.g. ROFS2 from ROFS3)
  rofstool.py add-scan <outdir>
      appends files present under files/ but missing from the manifest, removes manifest
      entries whose file was deleted (hidden entries are kept)

Layout rules (reverse-engineered, verified by byte-identical round trips):
  * header 0x30 bytes, directory tree from 0x30
  * dir  = {u16 size, u8 0xff, u8 0x0c, u32 fileBlockAddr, u32 fileBlockSize} + subdir entries;
           entries 4-aligned except the last; then a sort table {u16 nsub, u16 nfile,
           u16 subOff/4[...], u16 fileOff/4[...]} (sorted by folded name); next dir 4-aligned
  * entry = {u16 size, u8 uids[16], u8 nameOff=0x1e, u8 att, u32 size, u32 addr, u8 attx, u8 namelen, utf16 name}
  * file blocks follow the tree in directory order, then file data (4-aligned) in the same order
  * hidden file: size 0, addr 0xFFFFFFFF, uids zero
"""
import sys, os, struct, json

HIDDEN = 0xFFFFFFFF


def fold(name):
    return name.lower()


# ------------------------------------------------------------------ unpack
def unpack(img_path, outdir, offset=0):
    with open(img_path, 'rb') as f:
        f.seek(offset)
        hdr = f.read(0x30)
        assert hdr[:4] in (b'ROFS', b'ROFx'), hdr[:4]
        imgsize = struct.unpack_from('<I', hdr, 0x24)[0]
        f.seek(offset)
        b = f.read(imgsize)
    (magic, hsize, reserved, ver, dto, dts, feo, fes) = struct.unpack_from('<4sBBHIIII', b, 0)
    tail = b[0x18:0x30]
    man = {
        'magic': magic.decode(), 'header_size': hsize, 'reserved': reserved, 'format_version': ver,
        'header_tail_hex': tail.hex(),          # time(8) version(4) imagesize(4) checksum(4) maxsize(4)
        'dirs': [], 'data_order': [],
    }
    dirs_by_off = {}
    order = []          # (offset, path)
    data_items = []     # (addr, path)

    def entry(off):
        ss = struct.unpack_from('<H', b, off)[0]
        uids = b[off + 2:off + 18]
        noff, att, fsize, faddr, attx, nlen = struct.unpack_from('<BBIIBB', b, off + 18)
        name = b[off + 30:off + 30 + 2 * nlen].decode('utf-16le')
        return dict(ss=ss, uids=uids, noff=noff, att=att, size=fsize, addr=faddr, attx=attx, name=name)

    def entries(off, size):
        end = off + size
        out = []
        while off < end:
            e = entry(off)
            out.append((off, e))
            off += (e['ss'] + 3) & ~3
        return out

    used_names = {}

    def walk(doff, path):
        ss, pad, first, fba, fbs = struct.unpack_from('<HBBII', b, doff)
        d = {'path': path, 'subdirs': [], 'files': []}
        if pad != 0xff: d['pad'] = pad
        subs = entries(doff + first, ss - first)
        for o, e in subs:
            sd = {'name': e['name']}
            if e['att'] != 0x10: sd['att'] = e['att']
            if e['attx'] != 0xff: sd['attx'] = e['attx']
            if e['uids'] != b'\xff' * 16: sd['uids_hex'] = e['uids'].hex()
            d['subdirs'].append(sd)
        if fbs:
            for o, e in entries(fba, fbs):
                fe = {'name': e['name']}
                if e['att'] != 0x01: fe['att'] = e['att']
                if e['attx'] != 0xff: fe['attx'] = e['attx']
                if e['addr'] == HIDDEN:
                    fe['hidden'] = True
                    if e['size']: fe['hidden_size'] = e['size']
                    if e['uids'] != b'\0' * 16: fe['uids_hex'] = e['uids'].hex()
                else:
                    data = b[e['addr']:e['addr'] + e['size']]
                    rel = (path + e['name']).lstrip('/')
                    key = rel.lower()
                    if key in used_names:          # duplicate name in same dir
                        used_names[key] += 1
                        rel = rel + '~dup%d' % used_names[key]
                        fe['store'] = rel
                    else:
                        used_names[key] = 0
                    p = os.path.join(outdir, 'files', rel)
                    os.makedirs(os.path.dirname(p), exist_ok=True)
                    with open(p, 'wb') as o_: o_.write(data)
                    exp = (data[:16] + b'\xff' * 16)[:16]
                    if e['uids'] != exp: fe['uids_hex'] = e['uids'].hex()
                    data_items.append((e['addr'], e['size'], fe.get('store', rel)))
                d['files'].append(fe)
        order.append((doff, d))
        for o, e in subs:
            walk(e['addr'], path + e['name'] + '/')

    walk(dto, '/')
    order.sort(key=lambda x: x[0])
    man['dirs'] = [d for _, d in order]
    data_items.sort()                      # by address; empty files sit before data at the same address
    man['data_order'] = [p for _, _, p in data_items]
    data_end = max((a + s for a, s, _ in data_items), default=0)
    man['image_size_aligned'] = imgsize != data_end and imgsize == (data_end + 3) & ~3
    os.makedirs(outdir, exist_ok=True)
    with open(os.path.join(outdir, 'manifest.json'), 'w') as f:
        json.dump(man, f, indent=1, ensure_ascii=False)
    nfiles = sum(len(d['files']) for d in man['dirs'])
    print('unpacked %d dirs, %d file entries (%d with data) -> %s' % (len(man['dirs']), nfiles, len(data_items), outdir))


# ------------------------------------------------------------------ pack
def ent_size(name):
    return 30 + 2 * len(name)


def block_size(names):
    if not names: return 0
    s = 0
    for n in names[:-1]: s += (ent_size(n) + 3) & ~3
    return s + ent_size(names[-1])


def a4(x):
    return (x + 3) & ~3


def pack(indir, img_path):
    man = json.load(open(os.path.join(indir, 'manifest.json')))
    dirs = man['dirs']
    by_path = {d['path']: d for d in dirs}
    # 1. directory structs
    off = 0x30
    for d in dirs:
        d['_ss'] = 0x0c + block_size([s['name'] for s in d['subdirs']])
        d['_off'] = off
        sort_len = 4 + 2 * (len(d['subdirs']) + len(d['files']))
        d['_end'] = off + d['_ss'] + sort_len
        off = a4(off + a4(d['_ss']) + sort_len)   # builder reserves an aligned struct, gap = 0xff
    tree_end = off
    # 2. file blocks
    for d in dirs:
        names = [f['name'] for f in d['files']]
        if names:
            d['_fba'] = off
            d['_fbs'] = block_size(names)
            off = a4(off + d['_fbs'])
        else:
            d['_fba'] = 0; d['_fbs'] = 0
    fe_end = off
    # 3. data
    file_by_store = {}
    for d in dirs:
        for f in d['files']:
            if not f.get('hidden'):
                file_by_store[f.get('store', (d['path'] + f['name']).lstrip('/'))] = f
    data_blobs = []
    for rel in man['data_order']:
        f = file_by_store[rel]
        data = open(os.path.join(indir, 'files', rel), 'rb').read()
        f['_addr'] = off; f['_size'] = len(data)
        data_blobs.append((off, data))
        off = a4(off + len(data))
    img_size = (data_blobs[-1][0] + len(data_blobs[-1][1])) if data_blobs else fe_end
    if man.get('image_size_aligned'):
        img_size = a4(img_size)
    out = bytearray(b'\xff' * a4(img_size))       # all gaps/padding are 0xff in Nokia-built images

    def put_entry(pos, name, uids, att, size, addr, attx):
        n = ent_size(name)
        struct.pack_into('<H', out, pos, a4(n))      # stored size is aligned, pad = 0xff
        out[pos + 2:pos + 18] = uids
        struct.pack_into('<BBIIBB', out, pos + 18, 0x1e, att, size, addr, attx, len(name))
        out[pos + 30:pos + n] = name.encode('utf-16le')
        out[pos + n:pos + a4(n)] = b'\xff' * (a4(n) - n)

    for d in dirs:
        o = d['_off']
        struct.pack_into('<HBBII', out, o, d['_ss'], d.get('pad', 0xff), 0x0c, d['_fba'], d['_fbs'])
        pos = o + 0x0c
        sub_offs = []
        for s in d['subdirs']:
            child = by_path[d['path'] + s['name'] + '/']
            uids = bytes.fromhex(s['uids_hex']) if 'uids_hex' in s else b'\xff' * 16
            put_entry(pos, s['name'], uids, s.get('att', 0x10), child['_ss'], child['_off'], s.get('attx', 0xff))
            sub_offs.append(((pos - o) // 4, s['name']))
            pos += a4(ent_size(s['name']))
        file_offs = []
        pos = d['_fba']
        for f in d['files']:
            if f.get('hidden'):
                uids = bytes.fromhex(f['uids_hex']) if 'uids_hex' in f else b'\0' * 16
                size, addr = f.get('hidden_size', 0), HIDDEN
            else:
                size, addr = f['_size'], f['_addr']
                if 'uids_hex' in f:
                    uids = bytes.fromhex(f['uids_hex'])
                else:
                    uids = None              # = first 16 data bytes, filled in after data is placed
                    f['_uidpos'] = pos + 2
            put_entry(pos, f['name'], uids or b'\0' * 16, f.get('att', 0x01), size, addr, f.get('attx', 0xff))
            file_offs.append(((pos - d['_fba']) // 4, f['name']))
            pos += a4(ent_size(f['name']))
        # sort table
        st = o + d['_ss']
        subs_sorted = [x[0] for x in sorted(sub_offs, key=lambda x: (fold(x[1]), x[0]))]
        files_sorted = [x[0] for x in sorted(file_offs, key=lambda x: (fold(x[1]), x[0]))]
        struct.pack_into('<HH', out, st, len(sub_offs), len(file_offs))
        for i, v in enumerate(subs_sorted + files_sorted):
            struct.pack_into('<H', out, st + 4 + 2 * i, v)
        nxt = a4(o + a4(d['_ss']) + 4 + 2 * (len(sub_offs) + len(file_offs)))
        out[d['_end']:nxt] = b'\xff' * (nxt - d['_end'])
    for addr, data in data_blobs:
        out[addr:addr + len(data)] = data
    for d in dirs:
        for f in d['files']:
            if '_uidpos' in f:
                p = f['_uidpos']; a = f['_addr']
                out[p:p + 16] = (bytes(out[a:a + min(16, f['_size'])]) + b'\xff' * 16)[:16]
    # header
    tail = bytearray.fromhex(man['header_tail_hex'])
    struct.pack_into('<I', tail, 0x24 - 0x18, img_size)
    struct.pack_into('<4sBBHIIII', out, 0, man['magic'].encode(), man['header_size'], man['reserved'],
                     man['format_version'], 0x30, tree_end - 0x30, tree_end, fe_end - tree_end)
    out[0x18:0x30] = tail
    with open(img_path, 'wb') as f:
        f.write(bytes(out[:img_size]))
    print('packed %d bytes -> %s' % (img_size, img_path))


# ------------------------------------------------------------------ add-scan
def add_scan(indir):
    man = json.load(open(os.path.join(indir, 'manifest.json')))
    root = os.path.join(indir, 'files')
    by_path = {d['path']: d for d in man['dirs']}
    known = set()
    for d in man['dirs']:
        for f in d['files']:
            if not f.get('hidden'):
                known.add(f.get('store', (d['path'] + f['name']).lstrip('/')))
    # removals
    removed = 0
    for d in man['dirs']:
        keep = []
        for f in d['files']:
            rel = f.get('store', (d['path'] + f['name']).lstrip('/'))
            if f.get('hidden') or os.path.exists(os.path.join(root, rel)):
                keep.append(f)
            else:
                removed += 1
                if rel in man['data_order']: man['data_order'].remove(rel)
        d['files'] = keep
    # additions
    added = 0
    for dp, dn, fn in os.walk(root):
        for n in sorted(fn):
            rel = os.path.relpath(os.path.join(dp, n), root).replace(os.sep, '/')
            if rel in known: continue
            parts = rel.split('/')
            path = '/'
            for part in parts[:-1]:
                child = path + part + '/'
                if child not in by_path:
                    nd = {'path': child, 'subdirs': [], 'files': []}
                    man['dirs'].append(nd); by_path[child] = nd
                    by_path[path]['subdirs'].append({'name': part})
                path = child
            by_path[path]['files'].append({'name': parts[-1]})
            man['data_order'].append(rel)
            added += 1
    json.dump(man, open(os.path.join(indir, 'manifest.json'), 'w'), indent=1, ensure_ascii=False)
    print('add-scan: +%d files, -%d files' % (added, removed))


# ------------------------------------------------------------------ hide
def hide(indir, paths):
    man = json.load(open(os.path.join(indir, 'manifest.json')))
    by_path = {d['path']: d for d in man['dirs']}
    for rp in paths:
        parts = rp.strip('/').split('/')
        path = '/'
        for part in parts[:-1]:
            child = path + part + '/'
            if child not in by_path:
                nd = {'path': child, 'subdirs': [], 'files': []}
                man['dirs'].append(nd); by_path[child] = nd
                by_path[path]['subdirs'].append({'name': part})
            path = child
        d = by_path[path]
        if any(f['name'].lower() == parts[-1].lower() for f in d['files']):
            print('skip (already present): ' + rp); continue
        d['files'].append({'name': parts[-1], 'hidden': True})
        print('hidden: ' + path + parts[-1])
    json.dump(man, open(os.path.join(indir, 'manifest.json'), 'w'), indent=1, ensure_ascii=False)


if __name__ == '__main__':
    a = sys.argv[1:]
    if not a: print(__doc__); sys.exit(1)
    if a[0] == 'unpack':
        off = int(a[a.index('--offset') + 1], 0) if '--offset' in a else 0
        unpack(a[1], a[2], off)
    elif a[0] == 'pack':
        pack(a[1], a[2])
    elif a[0] == 'hide':
        hide(a[1], a[2:])
    elif a[0] == 'add-scan':
        add_scan(a[1])
    else:
        print(__doc__); sys.exit(1)
