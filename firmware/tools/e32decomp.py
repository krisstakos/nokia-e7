#!/usr/bin/env python3
"""Decompress a Symbian E32 image (EXE/DLL) to a flat uncompressed file.

usage: e32decomp.py in.dll out.bin [--info]
Supports compression types 0 (none), 0x101F7AFC (Symbian deflate), 0x102822AA (byte-pair).
Output = header (as-is, compression field cleared) + decompressed body, i.e. an uncompressed E32 image.
"""
import sys, struct

DEFLATE, BYTEPAIR = 0x101F7AFC, 0x102822AA

# ---------------------------------------------------------------- bit input (MSB first)
class Bits:
    def __init__(self, data, pos=0):
        self.d = data; self.p = pos * 8
    def read(self, n):
        v = 0
        for _ in range(n):
            byte = self.d[self.p >> 3]
            v = (v << 1) | ((byte >> (7 - (self.p & 7))) & 1)
            self.p += 1
        return v
    def bit(self):
        byte = self.d[self.p >> 3]
        b = (byte >> (7 - (self.p & 7))) & 1
        self.p += 1
        return b

MAXLEN = 27
# Fixed decode tree for the code-length "meta" alphabet (from Symbian huffman.cpp,
# as reproduced in EKA2L1 src/emu/common/src/flate.cpp)
META_TREE = [0x0004006c,0x00040064,0x0004005c,0x00040050,0x00040044,0x0004003c,0x00040034,
             0x00040021,0x00040023,0x00040025,0x00040027,0x00040029,0x00040014,0x0004000c,
             0x00040035,0x00390037,0x00330031,0x0004002b,0x002f002d,0x001f001d,0x001b0019,
             0x00040013,0x00170015,0x0004000d,0x0011000f,0x000b0009,0x00070003,0x00050001]

def huff(bits, tree):
    """walk a Symbian packed decode tree"""
    idx = 0; h = 0
    while True:
        idx += (h >> 16) >> 2
        h = tree[idx]
        if bits.bit() == 0:
            h = (h << 16) & 0xffffffff
        if h & 0x10000:
            return h >> 17

def build_tree(lengths, sym_base=0):
    """port of Huffman::Decoding -> packed tree"""
    n = len(lengths)
    tree = list(lengths)
    counts = [0] * MAXLEN; codes = 0
    for l in lengths:
        if l > 0: counts[l - 1] += 1; codes += 1
    lvl = [0] * MAXLEN; lit = codes
    for i in range(MAXLEN):
        lvl[i] = lit; lit -= counts[i]
    sb = (sym_base << 17) + (1 << 16)
    for i in range(n):
        l = tree[i] & 0xff
        if l:
            lvl[l - 1] -= 1
            tree[lvl[l - 1]] |= (i << 17) + sb
    if codes == 1:
        term = (tree[0] >> 16) & 0xff
        tree[0] = term | (term << 16)
    elif codes > 1:
        def sub(ptr, val, li):
            left = lvl[li]; li += 1
            if left > val:
                sub0 = sub(ptr, val, li)
                ptr = sub(sub0, val - (ptr - sub0) - 1, li)
                branch0 = (sub0 - (ptr - 1)) * 4
                ptr -= 1; tree[ptr] = (4 << 16) | (branch0 & 0xffff)
            elif left == val:
                term0 = tree[val]; val -= 1
                ptr = sub(ptr, val, li)
                ptr -= 1; tree[ptr] = (4 << 16) | (term0 >> 16)
            else:
                term0 = tree[val]; term1 = tree[val - 1]
                ptr -= 1; tree[ptr] = ((term1 >> 16) << 16) | (term0 >> 16)
            return ptr
        sys.setrecursionlimit(10000)
        sub(codes - 1, codes - 1, 0)
    return tree

def internalize(bits, ncodes):
    lst = list(range(MAXLEN + 1)); last = 0
    out = []; rl = 0
    while len(out) + rl < ncodes:
        c = huff(bits, META_TREE)
        if c < 2:
            rl += rl + c + 1
        else:
            out.extend([last] * rl); rl = 0
            c -= 1
            lst[0] = last
            last = lst[c]
            lst[1:c + 1] = lst[0:c]
            out.append(last)
    out.extend([last] * rl)
    return out[:ncodes]

LITERALS, LENGTHS, DISTS = 256, 28, 44
LITLENS = LITERALS + LENGTHS + 1
EOS = LITERALS + LENGTHS

def xtra_decode(bits, code):
    if code < 8: return code
    x = (code >> 2) - 1
    code -= x << 2
    code <<= x
    return code | bits.read(x)

def inflate(data, pos, outlen):
    bits = Bits(data, pos)
    lens = internalize(bits, LITLENS + DISTS)
    lt = build_tree(lens[:LITLENS]); dt = build_tree(lens[LITLENS:])
    out = bytearray()
    while len(out) < outlen:
        c = huff(bits, lt)
        if c < LITERALS:
            out.append(c); continue
        if c == EOS: break
        ln = xtra_decode(bits, c - LITERALS) + 3
        d = xtra_decode(bits, huff(bits, dt)) + 1
        for _ in range(ln):
            out.append(out[-d])
    return bytes(out)

# ---------------------------------------------------------------- byte-pair
def bp_page(src):
    p = 0; n = src[p]; p += 1
    pairs = {}; marker = None
    if n:
        marker = src[p]; p += 1
        if n < 32:
            for _ in range(n):
                t = src[p]; pairs[t] = (src[p + 1], src[p + 2]); p += 3
        else:
            mask = src[p:p + 32]; p += 32
            for t in range(256):
                if mask[t >> 3] & (1 << (t & 7)):
                    pairs[t] = (src[p], src[p + 1]); p += 2
    out = bytearray()
    def expand(t):
        st = [t]
        while st:
            x = st.pop()
            if x in pairs:
                a, b = pairs[x]; st.append(b); st.append(a)
            else:
                out.append(x)
    while p < len(src):
        t = src[p]; p += 1
        if t == marker:
            out.append(src[p]); p += 1
        elif t in pairs:
            expand(t)
        else:
            out.append(t)
    return bytes(out)

def bp_blob(data, pos):
    size_of_data, decomp, npages = struct.unpack_from('<iiH', data, pos)
    sizes = struct.unpack_from('<%dH' % npages, data, pos + 10)
    p = pos + 10 + 2 * npages
    out = bytearray()
    for s in sizes:
        out += bp_page(data[p:p + s]); p += s
    assert len(out) == decomp, (len(out), decomp)
    return bytes(out), p

# ---------------------------------------------------------------- main
def decompress(raw):
    comp = struct.unpack_from('<I', raw, 0x1c)[0]
    code_size = struct.unpack_from('<I', raw, 0x30)[0]
    code_off = struct.unpack_from('<I', raw, 0x64)[0]
    hdr = bytearray(raw[:code_off])
    if comp == 0:
        return raw, comp
    unc = struct.unpack_from('<I', raw, 0x7c)[0]
    if comp == DEFLATE:
        body = inflate(raw, code_off, unc)
    elif comp == BYTEPAIR:
        code, p = bp_blob(raw, code_off)
        rest, p = bp_blob(raw, p) if len(code) < unc else (b'', p)
        body = code + rest
    else:
        raise ValueError('unknown compression %08x' % comp)
    if len(body) != unc:
        print('warning: size %d != expected %d' % (len(body), unc), file=sys.stderr)
    struct.pack_into('<I', hdr, 0x1c, 0)
    return bytes(hdr) + body[:unc], comp

if __name__ == '__main__':
    raw = open(sys.argv[1], 'rb').read()
    img, comp = decompress(raw)
    open(sys.argv[2], 'wb').write(img)
    print('%s: comp=%08x -> %d bytes' % (sys.argv[1], comp, len(img)))
