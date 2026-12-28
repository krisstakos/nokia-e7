"""Bounce's .hgr scenes and .ntx pictures: read them whole, write them back.

Everything is big-endian except vertices, indices and .ntx. A scene is a header
and ten sections, 00 pictures and materials, 01 shapes, 02 mesh nodes, 03 cameras,
04 lights, 05 dummies, 06, 07, 08 animations, 09 properties (the scripts). Sections
that are not understood are kept as they are. A node's parent counts the mesh nodes
first, then the cameras, then the dummies. Y is up; the ball is about 100 wide."""
import struct

MARK = b'\x12\x34\x56'


class R:
    def __init__(s, d, o=0): s.d, s.o = d, o
    def u(s, f):
        r = struct.unpack_from('>' + f, s.d, s.o); s.o += struct.calcsize('>' + f)
        return r if len(r) > 1 else r[0]
    def s(s):
        n = s.u('H'); s.o += n
        return s.d[s.o - n:s.o].decode('latin1')


def ws(t): return struct.pack('>H', len(t)) + t.encode('latin1')


class Shape:
    """attrs: [name, format, (scale, bias x, y, z), flat list of numbers]"""
    def __init__(s, attrs, idx, mat, kind=3): s.attrs, s.idx, s.mat, s.kind = attrs, idx, mat, kind
    @property
    def nv(s): return len(s.attrs[0][3]) // int(s.attrs[0][1][1])
    @staticmethod
    def make(pos, uv, tris, mat):
        """from plain numbers: positions, texture places (0..1 = once), triangles"""
        lo = [min(p[k] for p in pos) for k in range(3)]; hi = [max(p[k] for p in pos) for k in range(3)]
        sc = max(max(h - l for h, l in zip(hi, lo)) / 16383, 1e-5)          # the game's files stay in 14 bits
        P = [int(round((p[k] - lo[k]) / sc)) for p in pos for k in range(3)]
        us = 1 / 4096; assert all(0 <= c < 7.99 for t in uv for c in t), 'texture place out of range'
        U = [int(round(c / us)) for t in uv for c in t]
        return Shape([['DT_POSITION', 'V3_16', (sc, *lo), P], ['DT_TEX0', 'V2_16', (us, 0.0, 0.0, 0.0), U]],
                     [i for t in tris for i in t], mat)


class Node:
    def __init__(s, name, m=None, par=-1, shapes=None, flags=None, id=0, box=None, tail=0):
        s.name, s.m, s.par, s.shapes, s.flags, s.id, s.box, s.tail = name, list(m or IDENT), par, shapes, flags, id, box, tail


IDENT = (1.0, 0, 0, 0, 0, 1.0, 0, 0, 0, 0, 1.0, 0)


class Scene:
    def __init__(s, path):
        d = open(path, 'rb').read(); r = R(d, d.find(MARK + b'\0'))
        s.head = d[:r.o]; r.o += 4
        s.tex = [[r.s(), r.u('I')] for _ in range(r.u('I'))]
        s.mats = []
        for _ in range(r.u('I')):
            name, shader, flags = r.s(), r.s(), r.u('I')
            t = [[r.s(), r.u('H')] for _ in range(r.u('B'))]
            v = [[r.s(), list(r.u('4f'))] for _ in range(r.u('B'))]
            f = [[r.s(), r.u('f')] for _ in range(r.u('B'))]
            s.mats.append([name, shader, flags, t, v, f])
        s.shapes = []
        assert d[r.o:r.o + 4] == MARK + b'\1', path; r.o += 4
        for _ in range(r.u('I')):
            nv, ni = r.u('II'); at = [[r.s(), r.s(), None, None] for _ in range(r.u('B'))]
            mat, kind = r.u('HH')
            for a in at: a[2] = r.u('4f')
            for a in at:
                k = nv * int(a[1][1]); assert a[1].endswith('_16'), a[1]
                a[3] = list(struct.unpack_from('<%dH' % k, d, r.o)); r.o += k * 2
            idx = list(struct.unpack_from('<%dH' % ni, d, r.o)); r.o += ni * 2 + 1      # and a zero
            s.shapes.append(Shape(at, idx, mat, kind))
        assert d[r.o:r.o + 4] == MARK + b'\2', path; r.o += 4
        s.mesh = []
        for _ in range(r.u('I')):
            name, m, fl, i, par = r.s(), r.u('12f'), r.u('I'), r.u('I'), r.u('i')
            sh = [r.u('I') for _ in range(r.u('I'))]
            s.mesh.append(Node(name, m, par, sh, fl, i, None, r.u('I')))
        b = d.find(MARK + b'\5', r.o); s.sec34 = d[r.o:b]; r.o = b + 4
        s.ncam = struct.unpack_from('>I', s.sec34, 4)[0]
        s.dummy = []
        for _ in range(r.u('I')):
            name, m, fl, i, par = r.s(), r.u('12f'), r.u('I'), r.u('I'), r.u('i')
            s.dummy.append(Node(name, m, par, None, fl, i, r.u('6f')))
        b = d.rfind(MARK + b'\x09'); s.sec678 = d[r.o:b]; r.o = b + 4
        s.props = [[r.s(), r.s()] for _ in range(r.u('I'))]
        s.rest = d[r.o:]

    def still(s):
        """give every node such a record; there must be one for each, in order"""
        at = s.sec678.index(MARK + b'\x08'); every = s.mesh + s.dummy; assert not s.ncam
        s.sec678 = s.sec678[:at + 4] + struct.pack('>I', len(every)) + b''.join(still(n) for n in every)

    def write(s, path):
        o = [s.head, MARK + b'\0', struct.pack('>I', len(s.tex))]
        o += [ws(n) + struct.pack('>I', k) for n, k in s.tex] + [struct.pack('>I', len(s.mats))]
        for name, sh, fl, t, v, f in s.mats:
            o.append(ws(name) + ws(sh) + struct.pack('>IB', fl, len(t)) + b''.join(ws(a) + struct.pack('>H', b) for a, b in t)
                     + bytes([len(v)]) + b''.join(ws(a) + struct.pack('>4f', *b) for a, b in v)
                     + bytes([len(f)]) + b''.join(ws(a) + struct.pack('>f', b) for a, b in f))
        o += [MARK + b'\1', struct.pack('>I', len(s.shapes))]
        for p in s.shapes:
            o.append(struct.pack('>IIB', p.nv, len(p.idx), len(p.attrs)) + b''.join(ws(a[0]) + ws(a[1]) for a in p.attrs)
                     + struct.pack('>HH', p.mat, p.kind) + b''.join(struct.pack('>4f', *a[2]) for a in p.attrs)
                     + b''.join(struct.pack('<%dH' % len(a[3]), *a[3]) for a in p.attrs) + struct.pack('<%dH' % len(p.idx), *p.idx) + b'\0')
        node = lambda n: ws(n.name) + struct.pack('>12fIIi', *n.m, n.flags, n.id, n.par)
        o += [MARK + b'\2', struct.pack('>I', len(s.mesh))]
        o += [node(n) + struct.pack('>I%dII' % len(n.shapes), len(n.shapes), *n.shapes, n.tail) for n in s.mesh]
        o += [s.sec34, MARK + b'\5', struct.pack('>I', len(s.dummy))] + [node(n) + struct.pack('>6f', *n.box) for n in s.dummy]
        o += [s.sec678, MARK + b'\x09', struct.pack('>I', len(s.props))] + [ws(a) + ws(b) for a, b in s.props] + [s.rest]
        open(path, 'wb').write(b''.join(o))


def quat(m):
    """x, y, z, w of a node matrix without scale"""
    a = [[m[r * 4 + c] for c in range(3)] for r in range(3)]; t = a[0][0] + a[1][1] + a[2][2]
    if t > 1e-3:
        w = (1 + t) ** .5 / 2; return [(a[2][1] - a[1][2]) / 4 / w, (a[0][2] - a[2][0]) / 4 / w, (a[1][0] - a[0][1]) / 4 / w, w]
    i = max(range(3), key=lambda k: a[k][k]); j, k = (i + 1) % 3, (i + 2) % 3
    q = [0] * 4; v = max(1e-9, 1 + a[i][i] - a[j][j] - a[k][k]) ** .5 / 2
    q[i] = v; q[j] = (a[j][i] + a[i][j]) / 4 / v; q[k] = (a[k][i] + a[i][k]) / 4 / v; q[3] = (a[k][j] - a[j][k]) / 4 / v
    return q


def still(n):
    """the animation record of a node that has none: one key, its own place"""
    m = n.m; sc = [sum(m[r * 4 + c] ** 2 for r in range(3)) ** .5 for c in range(3)]
    u = [m[r * 4 + c] / sc[c] if c < 3 else 0 for r in range(3) for c in range(4)]
    return (ws(n.name) + bytes.fromhex('1e1e1e000100000001') + struct.pack('>4f', m[3], m[7], m[11], 0) + bytes.fromhex('0000000100000004')
            + struct.pack('>4f', *quat(u)) + bytes.fromhex('00000001') + struct.pack('>4f', *sc, 0) + bytes.fromhex('40555555'))


def ntx_read(path):
    """a PIL picture, RGBA"""
    from PIL import Image
    d = open(path, 'rb').read(); w, h, fmt, npal, key = struct.unpack_from('<5H', d, 2)
    pal = struct.unpack_from('<%dH' % npal, d, 14) if npal else None; o = 14 + npal * 2
    px = d[o:o + w * h] if pal else struct.unpack_from('<%dH' % (w * h), d, o)
    out = bytearray()
    for i in px:
        c = pal[i] if pal else i
        if fmt == 15: out += bytes(((c >> 8 & 15) * 17, (c >> 4 & 15) * 17, (c & 15) * 17, (c >> 12) * 17))
        else: out += bytes(((c >> 11) * 255 // 31, (c >> 5 & 63) * 255 // 63, (c & 31) * 255 // 31, 0 if key and (not i if pal else not c) else 255))
    return Image.frombytes('RGBA', (w, h), bytes(out))


def ntx_write(path, im, key=True):
    """565 with a palette of up to 255 colours; alpha under a half is a hole"""
    from PIL import Image
    im = im.convert('RGBA'); w, h = im.size
    q = im.convert('RGB').quantize(250, method=Image.Quantize.MEDIANCUT, dither=Image.Dither.NONE)
    p = q.getpalette()[:750]; p += [0] * (750 - len(p))
    to = lambda r, g, b: (r >> 3) << 11 | (g >> 2) << 5 | b >> 3
    pal = [0] + [to(*p[i * 3:i * 3 + 3]) or 0x20 for i in range(250)]        # 0 is the hole
    a = im.getchannel('A').tobytes()
    px = bytes(0 if key and al < 128 else i + 1 for i, al in zip(q.tobytes(), a))
    open(path, 'wb').write(struct.pack('<BB6H', 4, 1, w, h, 7, len(pal), 1 if key else 0, 0) + struct.pack('<%dH' % len(pal), *pal) + px)
