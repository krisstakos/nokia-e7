#!/usr/bin/env python3
"""Extract / replace the ROFS image inside a Nokia BB5 .fpsx (template-based rebuild).

  fpsxpack.py extract <in.fpsx> <rofs.img>
      writes the ROFS image (exact imageSize bytes) found in the 0x54 data blocks
  fpsxpack.py replace <template.fpsx> <rofs.img> <out.fpsx> [--grow-to 0xADDR]
      re-emits the template block-by-block; 0x54 blocks covering the ROFS partition get their
      data replaced (old image area beyond the new size -> 0xFF) and checksums recomputed.
      Header, cert (0x5d) blocks, other partitions (e.g. IVE3B) and inter-block padding are
      copied byte-for-byte. If the new image does not fit in the existing blocks, --grow-to
      allows appending 0x40000-byte blocks up to (exclusive) the given flash address.
  fpsxpack.py verify <file.fpsx>
      checks every 0x54 block's data + header checksum

0x54 block header (19 bytes):
  54 01 17 0e 00 03 00 | u16 BE xor-checksum of data | 01 | u32 BE len | u32 BE addr | u8 ~sum(hdr[1:18])
CAVEAT: the FPSX header TLV 0xf4 carries a 4-byte checksum whose algorithm is unknown; it is
copied unchanged from the template (correct only for an unmodified image).
"""
import sys, struct

HDR54 = 19
HDR5D = 50


def xor16(data):
    """big-endian 16-bit XOR; odd trailing byte goes in the high half"""
    n = len(data) & ~1
    v = 0
    mv = memoryview(data)[:n].cast('H')         # native = little-endian on x86
    for w in mv:
        v ^= w
    v = ((v & 0xff) << 8) | (v >> 8)            # convert LE-word XOR to BE-word XOR
    if len(data) & 1:
        v ^= data[-1] << 8
    return v


def hdr_sum(h):
    return (~sum(h[1:18])) & 0xff


def parse(raw):
    """-> header bytes, list of items: ('gap', bytes) | ('blk', type, hdr(bytes), addr, data)"""
    assert raw[0] == 0xb2, 'not an fpsx'
    p = 5 + struct.unpack('>I', raw[1:5])[0]
    header = raw[:p]
    items = []
    while p < len(raw):
        t = raw[p]
        if t == 0xff:
            q = p
            while q < len(raw) and raw[q] == 0xff: q += 1
            items.append(('gap', raw[p:q])); p = q; continue
        hl = HDR54 if t == 0x54 else HDR5D if t == 0x5d else None
        if hl is None: raise ValueError('unknown block type %02x at %x' % (t, p))
        d = p + hl
        ln, addr = struct.unpack('>II', raw[d - 9:d - 1])
        items.append(('blk', t, raw[p:d], addr, raw[d:d + ln]))
        p = d + ln
    return header, items


def find_rofs(items):
    """locate ROFS image in the flat 0x54 data; returns (image_addr, imgsize, [block indexes])"""
    data = {i: (it[3], it[4]) for i, it in enumerate(items) if it[0] == 'blk' and it[1] == 0x54}
    for i, (addr, d) in sorted(data.items(), key=lambda x: x[1][0]):
        k = d.find(b'ROFS')
        while k >= 0:
            if d[k + 4] == 0x30 and (addr + k) % 0x1000 == 0:
                a = addr + k
                size = struct.unpack_from('<I', d, k + 0x24)[0]
                # blocks of this partition = contiguous address run starting at block i
                by_addr = {ba: j for j, (ba, bd) in data.items()}
                idx, cur = [], addr
                while cur in by_addr:
                    j = by_addr[cur]; idx.append(j); cur += len(data[j][1])
                return a, size, idx
            k = d.find(b'ROFS', k + 1)
    raise ValueError('no ROFS image found')


def flat(items, idx):
    base = items[idx[0]][3]
    buf = bytearray()
    for j in idx:
        assert items[j][3] == base + len(buf)
        buf += items[j][4]
    return base, buf


def make54(template_hdr, addr, data):
    h = bytearray(template_hdr)
    struct.pack_into('>H', h, 7, xor16(data))
    struct.pack_into('>II', h, 10, len(data), addr)
    h[18] = hdr_sum(h)
    return bytes(h)


def extract(fpsx, out):
    _, items = parse(open(fpsx, 'rb').read())
    a, size, idx = find_rofs(items)
    base, buf = flat(items, idx)
    open(out, 'wb').write(buf[a - base:a - base + size])
    print('ROFS @ %08x, %d bytes (%d data blocks) -> %s' % (a, size, len(idx), out))


def replace(tmpl, img_path, out, grow_to=None):
    raw = open(tmpl, 'rb').read()
    header, items = parse(raw)
    a, old_size, idx = find_rofs(items)
    base, buf = flat(items, idx)
    img = open(img_path, 'rb').read()
    assert img[:4] == b'ROFS', 'new image is not ROFS'
    off = a - base
    need = off + len(img)
    blen = len(items[idx[-1]][4])
    extra = []
    if need > len(buf):
        if grow_to is None:
            raise SystemExit('new image needs %d bytes, partition data blocks hold %d; use --grow-to'
                             % (len(img), len(buf) - off))
        while need > len(buf):
            na = base + len(buf)
            if na + 0x40000 > grow_to: raise SystemExit('image does not fit below %08x' % grow_to)
            extra.append(na); buf += b'\xff' * 0x40000
    # clear old image area, write new one
    buf[off:off + max(old_size, len(img))] = b'\xff' * max(old_size, len(img))
    buf[off:off + len(img)] = img
    # re-emit
    res = bytearray(header)
    pos = 0
    tmpl_hdr = items[idx[0]][2]
    for i, it in enumerate(items):
        if it[0] == 'gap':
            res += it[1]; continue
        _, t, h, addr, d = it
        if i in idx:
            nd = bytes(buf[addr - base:addr - base + len(d)])
            res += make54(h, addr, nd) + nd
            if i == idx[-1]:
                for na in extra:
                    nd = bytes(buf[na - base:na - base + 0x40000])
                    res += make54(tmpl_hdr, na, nd) + nd
        else:
            res += h + d
    open(out, 'wb').write(res)
    print('ROFS @ %08x: %d -> %d bytes, %d blocks rewritten%s -> %s' % (
        a, old_size, len(img), len(idx), (', +%d new' % len(extra)) if extra else '', out))
    if bytes(res) != raw:
        print('note: FPSX header TLV 0xf4 checksum copied from template (algorithm unknown)')


def verify(fpsx):
    _, items = parse(open(fpsx, 'rb').read())
    ok = bad = 0
    for it in items:
        if it[0] == 'blk' and it[1] == 0x54:
            h, d = it[2], it[4]
            good = struct.unpack_from('>H', h, 7)[0] == xor16(d) and h[18] == hdr_sum(h)
            ok += good; bad += not good
            if not good: print('BAD block @ %08x' % it[3])
    print('%s: %d data blocks OK, %d bad' % (fpsx, ok, bad))
    return bad == 0


if __name__ == '__main__':
    a = sys.argv[1:]
    if not a: print(__doc__); sys.exit(1)
    if a[0] == 'extract': extract(a[1], a[2])
    elif a[0] == 'replace':
        g = int(a[a.index('--grow-to') + 1], 0) if '--grow-to' in a else None
        replace(a[1], a[2], a[3], g)
    elif a[0] == 'verify': sys.exit(0 if all([verify(f) for f in a[1:]]) else 1)
    else: print(__doc__); sys.exit(1)
