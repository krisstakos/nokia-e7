#!/usr/bin/env python3
"""ROFS web editor: drop in a firmware .zip (or a single .fpsx), edit the ROFS file systems,
get back a flashable .zip with the same layout (changed .fpsx rebuilt, .vpl CRCs patched).

Standard library only. Reuses tools/rofstool.py and tools/fpsxpack.py.

  python3 server.py [--host 127.0.0.1] [--port 8626]

env: WORKSPACE (projects), FIRMWARE_DIR (read-only folder offered in "New project"), TOOLS_DIR,
     ALLOWED_HOSTS (comma list of accepted Host names; default localhost,127.0.0.1,::1)
"""
import os, sys, io, re, json, shutil, hashlib, struct, threading, tempfile, contextlib, time
import traceback, datetime, argparse, filecmp, zipfile, zlib
from http.server import ThreadingHTTPServer, BaseHTTPRequestHandler
from pathlib import Path
from urllib.parse import urlparse, parse_qs, quote

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.environ.get('TOOLS_DIR', os.path.join(HERE, '..', 'tools')))
import rofstool, fpsxpack, e32decomp  # noqa: E402
sys.path.insert(0, HERE)
import components, importer, e7hid, lockscreen, preinstall, sysaprestart, tweaks  # noqa: E402

WS = os.path.realpath(os.environ.get('WORKSPACE', os.path.join(HERE, '..', 'workspace')))
FW = os.path.realpath(os.environ.get('FIRMWARE_DIR', os.path.join(HERE, '..')))
STATIC = os.path.join(HERE, 'static')
ALLOWED_HOSTS = set(h.strip().lower() for h in
                    os.environ.get('ALLOWED_HOSTS', 'localhost,127.0.0.1,::1').split(',') if h.strip())
LOCK = threading.RLock()          # one mutation/build at a time
CHUNK = 1 << 20
ZIP_MAX_BYTES = 4 << 30           # uncompressed size limit for uploaded zips
ZIP_MAX_FILES = 2000


class HTTPError(Exception):
    def __init__(self, code, msg):
        super().__init__(msg); self.code = code; self.msg = msg


def jload(p):
    with open(p, encoding='utf-8') as f: return json.load(f)


def jsave(p, o):
    tmp = p + '.tmp'
    with open(tmp, 'w', encoding='utf-8') as f: json.dump(o, f, indent=1, ensure_ascii=False)
    os.replace(tmp, p)


def crc32_file(path):
    c = 0
    with open(path, 'rb') as f:
        for b in iter(lambda: f.read(CHUNK), b''): c = zlib.crc32(b, c)
    return c


def md5_file(path):
    h = hashlib.md5()
    with open(path, 'rb') as f:
        for b in iter(lambda: f.read(CHUNK), b''): h.update(b)
    return h.hexdigest()


# ------------------------------------------------------------------ names & paths
NAME_RE = re.compile(r'^[A-Za-z0-9][A-Za-z0-9._-]{0,63}$')
BAD_CH = set('<>:"/\\|?*')


def rom_parts(path):
    parts = [x for x in (path or '').replace('\\', '/').split('/') if x]
    for x in parts:
        if (x in ('.', '..') or len(x) > 120 or x != x.strip() or x.endswith('.')
                or any(c in BAD_CH or ord(c) < 32 for c in x)):
            raise HTTPError(400, 'invalid name: %r' % x)
    return parts


def safe_rel(name):
    """validate a path taken from a zip entry"""
    n = name.replace('\\', '/')
    parts = [x for x in n.split('/') if x]
    if (n.startswith('/') or re.match(r'^[A-Za-z]:', n) or any(x in ('.', '..') for x in parts)
            or any(ord(c) < 32 for c in n) or not parts):
        raise HTTPError(400, 'unsafe path in zip: %r' % name)
    return '/'.join(parts)


def under(root, rel):
    root = os.path.realpath(root)
    p = os.path.realpath(os.path.join(root, rel))
    if p != root and not p.startswith(root + os.sep):
        raise HTTPError(400, 'path escapes workspace')
    return p


def store_of(d, f):
    return f.get('store', (d['path'] + f['name']).lstrip('/'))


class Project:
    def __init__(self, name, must=True):
        if not NAME_RE.match(name or ''):
            raise HTTPError(400, 'project name: letters, digits, . _ - (max 64)')
        self.name = name
        self.d = os.path.join(WS, name)
        self.src = os.path.join(self.d, 'src')
        self.out = os.path.join(self.d, 'out')
        mp = os.path.join(self.d, 'meta.json')
        if must:
            if not os.path.isfile(mp): raise HTTPError(404, 'no such project')
            self.meta = jload(mp)

    def save_meta(self): jsave(os.path.join(self.d, 'meta.json'), self.meta)

    def part(self, pid):
        info = next((x for x in self.meta['parts'] if x['id'] == pid), None)
        if not info: raise HTTPError(404, 'no such partition')
        return Part(self, info)


class Part:
    def __init__(self, proj, info):
        self.proj, self.info, self.id = proj, info, info['id']
        self.d = os.path.join(proj.d, 'parts', self.id)
        self.rofs = os.path.join(self.d, 'rofs')
        self.files = os.path.join(self.rofs, 'files')
        self.orig = under(proj.src, info['fpsx'])
        self.orig_img = os.path.join(self.d, 'rofs_original.img')

    def man(self): return jload(os.path.join(self.rofs, 'manifest.json'))
    def save_man(self, m): jsave(os.path.join(self.rofs, 'manifest.json'), m)
    def disk(self, rel): return under(self.files, rel)
    def orig_index(self): return jload(os.path.join(self.d, 'original_index.json'))


# ------------------------------------------------------------------ manifest operations
def dir_index(m): return {d['path']: d for d in m['dirs']}


def find_dir(m, parts, create=False):
    by = dir_index(m)
    cur = by['/']
    for part in parts:
        s = next((s for s in cur['subdirs'] if s['name'].lower() == part.lower()), None)
        if s is None:
            if any(f['name'].lower() == part.lower() and not f.get('hidden') for f in cur['files']):
                raise HTTPError(409, '%s%s is a file' % (cur['path'], part))
            if not create: return None
            cur['subdirs'].append({'name': part})
            nd = {'path': cur['path'] + part + '/', 'subdirs': [], 'files': []}
            m['dirs'].append(nd); by[nd['path']] = nd
            cur = nd
        else:
            cur = by[cur['path'] + s['name'] + '/']
    return cur


def find_file(d, name, hidden=None):
    for f in d['files']:
        if f['name'].lower() == name.lower() and (hidden is None or bool(f.get('hidden')) == hidden):
            return f
    return None


def locate(m, parts):
    if not parts: raise HTTPError(400, 'empty path')
    d = find_dir(m, parts[:-1])
    f = d and (find_file(d, parts[-1], False) or find_file(d, parts[-1], True))
    if not f: raise HTTPError(404, 'not found: /' + '/'.join(parts))
    return d, f


def unique_store(m, rel):
    used = set(x.lower() for x in m['data_order'])
    if rel.lower() not in used: return rel, False
    i = 1
    while (rel + '~dup%d' % i).lower() in used: i += 1
    return rel + '~dup%d' % i, True


def op_put(p, m, parts, writer):
    """create or replace file at ROM path; writer(dest_path) writes the contents"""
    if not parts: raise HTTPError(400, 'empty path')
    d = find_dir(m, parts[:-1], create=True)
    name = parts[-1]
    if any(s['name'].lower() == name.lower() for s in d['subdirs']):
        raise HTTPError(409, 'a folder with that name exists')
    f = find_file(d, name, hidden=False)
    if f is None:
        f = find_file(d, name, hidden=True)
        if f is not None:                       # un-hide: hidden entry becomes a real file
            for k in ('hidden', 'hidden_size', 'uids_hex'): f.pop(k, None)
        else:
            f = {'name': name}; d['files'].append(f)
        rel, dup = unique_store(m, (d['path'] + f['name']).lstrip('/'))
        if dup: f['store'] = rel
        m['data_order'].append(rel)
    f.pop('uids_hex', None)                     # uids follow the new contents
    dst = p.disk(store_of(d, f))
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    writer(dst)
    return d['path'] + f['name']


def op_delete(p, m, parts, mask):
    d, f = locate(m, parts)
    if f.get('hidden'):
        if mask: return 'already hidden'
        d['files'].remove(f); return 'hidden entry removed'
    rel = store_of(d, f)
    if rel in m['data_order']: m['data_order'].remove(rel)
    fp = p.disk(rel)
    if os.path.exists(fp): os.remove(fp)
    if mask:
        d['files'][d['files'].index(f)] = {'name': f['name'], 'hidden': True}
        return 'deleted and hidden'
    d['files'].remove(f)
    return 'deleted'


def op_hide(p, m, parts):
    if not parts: raise HTTPError(400, 'empty path')
    d = find_dir(m, parts[:-1], create=True)
    if any(s['name'].lower() == parts[-1].lower() for s in d['subdirs']):
        raise HTTPError(409, 'cannot hide a folder, only files')
    if find_file(d, parts[-1], False): return op_delete(p, m, parts, True)
    if find_file(d, parts[-1], True): return 'already hidden'
    d['files'].append({'name': parts[-1], 'hidden': True})
    return 'hidden'


def op_rmdir(p, m, parts):
    if not parts: raise HTTPError(400, 'cannot remove the root folder')
    d = find_dir(m, parts)
    if not d: raise HTTPError(404, 'no such folder')
    parent = find_dir(m, parts[:-1])
    pref = d['path']
    for x in [x for x in m['dirs'] if x['path'].startswith(pref)]:
        for f in x['files']:
            if not f.get('hidden'):
                rel = store_of(x, f)
                if rel in m['data_order']: m['data_order'].remove(rel)
        m['dirs'].remove(x)
    leaf = pref[len(parent['path']):-1]
    parent['subdirs'] = [s for s in parent['subdirs'] if s['name'] != leaf]
    shutil.rmtree(p.disk(pref.strip('/')), ignore_errors=True)
    return 'folder removed'


def op_rename(p, m, parts, new):
    newp = rom_parts(new)
    if len(newp) != 1: raise HTTPError(400, 'new name must not contain /')
    new = newp[0]
    d, f = locate(m, parts)
    if new.lower() != f['name'].lower() and (find_file(d, new) or
                                             any(s['name'].lower() == new.lower() for s in d['subdirs'])):
        raise HTTPError(409, 'name already used in this folder')
    if not f.get('hidden'):
        old = store_of(d, f)
        f['name'] = new
        f.pop('store', None)
        rel = (d['path'] + new).lstrip('/')
        if rel.lower() != old.lower():
            rel, dup = unique_store(m, rel)
            if dup: f['store'] = rel
        m['data_order'][m['data_order'].index(old)] = rel
        src, dst = p.disk(old), p.disk(rel)
        if src != dst:
            os.makedirs(os.path.dirname(dst), exist_ok=True); os.replace(src, dst)
    else:
        f['name'] = new
    return d['path'] + new


# ------------------------------------------------------------------ change tracking
_md5 = {}


def md5_of(fp, st):
    k = (fp, st.st_size, st.st_mtime_ns)
    if k not in _md5: _md5[k] = md5_file(fp)
    return _md5[k]


def scan(p, m):
    cur = {}
    for d in m['dirs']:
        for f in d['files']:
            rp = d['path'] + f['name']
            if f.get('hidden'):
                cur[rp.lower() + '|hidden'] = {'path': rp, 'hidden': True}
            else:
                fp = p.disk(store_of(d, f))
                st = os.stat(fp)
                cur[store_of(d, f).lower()] = {'path': rp, 'size': st.st_size, 'md5': md5_of(fp, st)}
    return cur


def diff(orig, cur):
    ch = []
    for k, v in cur.items():
        o = orig.get(k)
        if v.get('hidden'):
            if not o: ch.append({'kind': 'hide', 'path': v['path']})
        elif not o: ch.append({'kind': 'add', 'path': v['path'], 'size': v['size']})
        elif o['md5'] != v['md5']: ch.append({'kind': 'mod', 'path': v['path'], 'size': v['size'], 'old': o['size']})
    for k, o in orig.items():
        if k not in cur:
            ch.append({'kind': 'unhide' if o.get('hidden') else 'del', 'path': o['path']})
    ch.sort(key=lambda c: c['path'].lower())
    return ch


def part_changes(part):
    m = part.man()
    return m, diff(part.orig_index(), scan(part, m))


# ------------------------------------------------------------------ file inspection
CAPS = ['TCB', 'CommDD', 'PowerMgmt', 'MultimediaDD', 'ReadDeviceData', 'WriteDeviceData', 'DRM',
        'TrustedUI', 'ProtServ', 'DiskAdmin', 'NetworkControl', 'AllFiles', 'SwEvent', 'NetworkServices',
        'LocalServices', 'ReadUserData', 'WriteUserData', 'Location', 'SurroundingsDD', 'UserEnvironment']


def e32info(b):
    if len(b) < 0x9c or b[16:20] != b'EPOC': return None
    u1, u2, u3 = struct.unpack_from('<III', b, 0)
    comp = struct.unpack_from('<I', b, 0x1c)[0]
    t = struct.unpack_from('<q', b, 0x24)[0]
    sid, vid, c0, c1 = struct.unpack_from('<IIII', b, 0x80)
    try:
        when = (datetime.datetime(1, 1, 1) + datetime.timedelta(microseconds=t)
                - datetime.timedelta(days=366)).strftime('%Y-%m-%d %H:%M')
    except (OverflowError, ValueError):
        when = '?'
    return {
        'type': {0x1000007a: 'EXE', 0x10000079: 'DLL'}.get(u1, '0x%08x' % u1),
        'uid2': '0x%08x' % u2, 'uid3': '0x%08x' % u3, 'sid': '0x%08x' % sid, 'vid': '0x%08x' % vid,
        'caps': [n for i, n in enumerate(CAPS) if c0 >> i & 1] + (['bits32+:0x%x' % c1] if c1 else []),
        'compression': {0: 'none', 0x101F7AFC: 'deflate', 0x102822AA: 'byte-pair'}.get(comp, '0x%08x' % comp),
        'built': when,
    }


BOMS = ((b'\xef\xbb\xbf', 'utf-8'), (b'\xff\xfe', 'utf-16-le'), (b'\xfe\xff', 'utf-16-be'))


def decode_text(b):
    if len(b) > 2 << 20: return None
    for bom, enc in BOMS:
        if b.startswith(bom):
            try: t = b[len(bom):].decode(enc)
            except UnicodeDecodeError: return None
            break
    else:
        bom, enc = b'', 'utf-8'
        if b'\0' in b: return None
        try: t = b.decode('utf-8')
        except UnicodeDecodeError: return None
    if any(ord(c) < 32 and c not in '\n\r\t\f\x1a' for c in t): return None
    crlf = '\r\n' in t
    return {'text': t.replace('\r\n', '\n'), 'encoding': enc, 'bom': bom.hex(), 'crlf': crlf}


def encode_text(t, enc, bom_hex, crlf):
    if enc not in ('utf-8', 'utf-16-le', 'utf-16-be'): raise HTTPError(400, 'bad encoding')
    t = t.replace('\r\n', '\n')
    if crlf: t = t.replace('\n', '\r\n')
    return bytes.fromhex(bom_hex or '') + t.encode(enc)


# ------------------------------------------------------------------ fpsx helpers
def cert_name(h):
    return h[3:-9][21:].lstrip(b'\xff').split(b'\0')[0].decode('latin1')


def fpsx_layout(path):
    with open(path, 'rb') as f: raw = f.read()
    header, items = fpsxpack.parse(raw)
    a, size, idx = fpsxpack.find_rofs(items)
    base, buf = fpsxpack.flat(items, idx)
    certs = sorted({(it[3], cert_name(it[2])) for it in items if it[0] == 'blk' and it[1] == 0x5d})
    part = max((c for c in certs if c[0] <= a), default=(0, '?'))[1]
    return raw, header, items, dict(rofs_addr=a, image_size=size, blocks=len(idx),
                                    capacity=len(buf) - (a - base), partition=part,
                                    data_end=base + len(buf))


def check_sort_tables(a):
    """every dir's sort table lists all entries, case-insensitively ordered (needed by the ROFS lookup)"""
    bad = []

    def names(off, size):
        out, end = [], off + size
        while off < end:
            ss = struct.unpack_from('<H', a, off)[0]; nl = a[off + 29]
            out.append((off, a[off + 30:off + 30 + 2 * nl].decode('utf-16le'), struct.unpack_from('<I', a, off + 24)[0]))
            off += (ss + 3) & ~3
        return out

    def walk(o, path):
        ss, _, f0, fba, fbs = struct.unpack_from('<HBBII', a, o)
        subs = names(o + f0, ss - f0); files = names(fba, fbs) if fbs else []
        ns, nf = struct.unpack_from('<HH', a, o + ss)
        t = struct.unpack_from('<%dH' % (ns + nf), a, o + ss + 4)
        sm = {x[0]: x[1] for x in subs}; fm = {x[0]: x[1] for x in files}
        sn = [sm.get(o + 4 * v) for v in t[:ns]]; fn = [fm.get(fba + 4 * v) for v in t[ns:]]
        if (ns != len(subs) or nf != len(files) or None in sn or None in fn
                or [s.lower() for s in sn] != sorted(s.lower() for s in sn)
                or [s.lower() for s in fn] != sorted(s.lower() for s in fn)):
            bad.append(path)
        for _, n, ad in subs: walk(ad, path + n + '/')
    walk(0x30, '/')
    return bad


def flat_entries(m):
    out = []
    for d in m['dirs']:
        for f in d['files']:
            out.append((d['path'] + f['name'], bool(f.get('hidden')), None if f.get('hidden') else store_of(d, f)))
    return out


# ------------------------------------------------------------------ VPL (variant packing list)
VPL_FILE_RE = re.compile(rb'<File>.*?</File>', re.S)


def vpl_entries(data):
    """[(name, crc_hex or None)]"""
    res = []
    for m in VPL_FILE_RE.finditer(data):
        blk = m.group(0)
        n = re.search(rb'<Name>([^<]+)</Name>', blk)
        c = re.search(rb'<Crc>([0-9A-Fa-f]{8})</Crc>', blk)
        if n: res.append((n.group(1).decode('utf-8', 'replace'), c.group(1).decode() if c else None))
    return res


def vpl_patch(data, new_crcs):
    """replace <Crc> of the named files; keeps every other byte (incl. hex case)"""
    done = []

    def fix(m):
        blk = m.group(0)
        n = re.search(rb'<Name>([^<]+)</Name>', blk)
        name = n.group(1).decode('utf-8', 'replace') if n else None
        if name in new_crcs:
            c = re.search(rb'<Crc>([0-9A-Fa-f]{8})</Crc>', blk)
            if c:
                old = c.group(1).decode()
                new = '%08x' % new_crcs[name]
                if old.isupper(): new = new.upper()
                done.append({'file': name, 'old': old, 'new': new})
                blk = blk[:c.start(1)] + new.encode() + blk[c.end(1):]
        return blk
    return VPL_FILE_RE.sub(fix, data), done


# ------------------------------------------------------------------ project creation
def part_id(partition, fpsx, used):
    m = re.search(r'ROFS\d', partition.upper())
    base = m.group(0).lower() if m else re.sub(r'[^a-z0-9]+', '-', os.path.splitext(os.path.basename(fpsx))[0].lower())[-24:]
    pid, i = base, 2
    while pid in used: pid = '%s-%d' % (base, i); i += 1
    return pid


def extract_zip(zpath, dest):
    entries = []
    with zipfile.ZipFile(zpath) as z:
        infos = z.infolist()
        if len(infos) > ZIP_MAX_FILES: raise HTTPError(400, 'zip has too many entries')
        if sum(i.file_size for i in infos) > ZIP_MAX_BYTES: raise HTTPError(400, 'zip too large when unpacked')
        for i in infos:
            if (i.external_attr >> 16) & 0o170000 == 0o120000: continue      # skip symlinks
            rel = safe_rel(i.filename)
            entries.append({'name': i.filename, 'rel': rel, 'dir': i.is_dir(), 'date': list(i.date_time)})
            target = under(dest, rel)
            if i.is_dir():
                os.makedirs(target, exist_ok=True); continue
            os.makedirs(os.path.dirname(target), exist_ok=True)
            with z.open(i) as s, open(target, 'wb') as d: shutil.copyfileobj(s, d, CHUNK)
    return entries


def create_project(proj, src_file, source_name, source_label):
    """src_file: a .zip or .fpsx already inside proj.d"""
    try:
        os.makedirs(proj.src, exist_ok=True)
        if source_name.lower().endswith('.zip'):
            kind = 'zip'
            entries = extract_zip(src_file, proj.src)
            os.remove(src_file)
        elif source_name.lower().endswith('.fpsx'):
            kind = 'fpsx'
            os.replace(src_file, os.path.join(proj.src, source_name))
            entries = [{'name': source_name, 'rel': source_name, 'dir': False, 'date': list(time.localtime()[:6])}]
        else:
            raise HTTPError(400, 'upload a firmware .zip or a .fpsx file')
        meta = dict(name=proj.name, kind=kind, source_name=source_name, source=source_label,
                    created=time.strftime('%Y-%m-%d %H:%M:%S'), entries=entries, parts=[], other_fpsx=[])
        # VPL
        vpls = [e['rel'] for e in entries if not e['dir'] and e['rel'].lower().endswith('.vpl')]
        meta['vpl'] = vpls[0] if len(vpls) == 1 else None
        # find ROFS partitions
        used = set()
        for e in entries:
            if e['dir'] or not e['rel'].lower().endswith('.fpsx'): continue
            path = under(proj.src, e['rel'])
            try:
                _, _, _, lay = fpsx_layout(path)
            except Exception:
                meta['other_fpsx'].append(e['rel']); continue
            pid = part_id(lay['partition'], e['rel'], used); used.add(pid)
            info = dict(id=pid, fpsx=e['rel'], **lay)
            info['warning'] = None if 'ROFS3' in lay['partition'] else (
                '%s lives in %s. A broken ROFS1/ROFS2 can stop the phone from booting (fixable by reflashing the '
                'original). Prefer ROFS3 for experiments.' % (lay['partition'], os.path.basename(e['rel'])))
            part = Part(proj, info)
            os.makedirs(part.d, exist_ok=True)
            with contextlib.redirect_stdout(io.StringIO()):
                fpsxpack.extract(path, part.orig_img)
                rofstool.unpack(part.orig_img, part.rofs)
            jsave(os.path.join(part.d, 'original_index.json'), scan(part, part.man()))
            meta['parts'].append(info)
        if not meta['parts']:
            raise HTTPError(400, 'no .fpsx with a ROFS file system found in %s' % source_name)
        meta['parts'].sort(key=lambda x: (x['id'] != 'rofs3', x['id']))      # ROFS3 first: safest to edit
        # VPL consistency of the source package
        if meta['vpl']:
            with open(under(proj.src, meta['vpl']), 'rb') as f: vdata = f.read()
            present = {os.path.basename(e['rel']): e['rel'] for e in entries if not e['dir']}
            meta['vpl_missing'] = [n for n, c in vpl_entries(vdata) if n not in present]
            meta['vpl_mismatch_in_source'] = [n for n, c in vpl_entries(vdata) if n in present and c
                                              and int(c, 16) != crc32_file(under(proj.src, present[n]))]
        proj.meta = meta
        proj.save_meta()
        return meta
    except HTTPError:
        shutil.rmtree(proj.d, ignore_errors=True); raise
    except Exception as e:
        traceback.print_exc()
        shutil.rmtree(proj.d, ignore_errors=True)
        raise HTTPError(400, 'could not read %s: %s' % (source_name, e))


# ------------------------------------------------------------------ build
def build_part(part, grow, outdir):
    """repack one partition into outdir/<fpsx basename>; returns result dict and new path"""
    img = os.path.join(outdir, part.id + '.rofs.img')
    fp = os.path.join(outdir, os.path.basename(part.info['fpsx']))
    log = io.StringIO(); checks = []
    with contextlib.redirect_stdout(log):
        rofstool.pack(part.rofs, img)
        try:
            fpsxpack.replace(part.orig, img, fp, grow)
        except SystemExit as e:
            raise HTTPError(400, '%s: %s' % (part.info['partition'], e))
        checks.append(('Data block checksums', fpsxpack.verify(fp)))
    with open(img, 'rb') as fh: imgb = fh.read()
    raw_o, hdr_o, items_o, lay_o = fpsx_layout(part.orig)
    raw_n, hdr_n, items_n, lay_n = fpsx_layout(fp)
    base, buf = fpsxpack.flat(items_n, fpsxpack.find_rofs(items_n)[2])
    a = lay_n['rofs_addr']
    checks.append(('Image read back from .fpsx matches', bytes(buf[a - base:a - base + lay_n['image_size']]) == imgb))
    lo, hi = lay_o['rofs_addr'] - 0x1000, max(lay_o['data_end'], lay_n['data_end'])

    def others(items):
        return [it[2] + it[4] for it in items if it[0] == 'blk' and not (it[1] == 0x54 and lo <= it[3] < hi)]
    checks.append(('Header, certificates and other partitions unchanged',
                   hdr_o == hdr_n and others(items_o) == others(items_n)))
    bad = check_sort_tables(imgb)
    checks.append(('Directory sort tables valid' + (' (bad: %s)' % ', '.join(bad[:3]) if bad else ''), not bad))
    with tempfile.TemporaryDirectory(dir=outdir) as t:
        with contextlib.redirect_stdout(io.StringIO()):
            rofstool.unpack(img, t)
        e1, e2 = flat_entries(part.man()), flat_entries(jload(os.path.join(t, 'manifest.json')))
        same = len(e1) == len(e2) and all(x[0] == y[0] and x[1] == y[1] for x, y in zip(e1, e2))
        if same:
            for x, y in zip(e1, e2):
                if x[2] and not filecmp.cmp(part.disk(x[2]), os.path.join(t, 'files', y[2]), shallow=False):
                    same = False; break
        checks.append(('Re-unpacked files identical to workspace (%d entries)' % len(e1), same))
    del raw_o, raw_n, buf
    return {'image_size': len(imgb), 'capacity': lay_n['capacity'], 'blocks': lay_n['blocks'],
            'checks': [{'name': n, 'ok': bool(ok)} for n, ok in checks],
            'ok': all(ok for _, ok in checks), 'log': log.getvalue()}, fp


def build_project(proj, grow_map, stamp=None, title=None):
    meta = proj.meta
    t0 = time.time()
    shutil.rmtree(proj.out, ignore_errors=True)
    work = os.path.join(proj.out, 'work'); os.makedirs(work)
    parts_res, replaced = [], {}                 # replaced: rel path in src -> new file
    pre, pre_res = pre_overlay(proj, work)       # partitions that also get the preinstalled packages
    if (stamp or title) and (pre or any(part_changes(Part(proj, i))[1] for i in meta['parts'])): stamp = version_stamp(proj, pre, work, stamp, title)
    else: stamp = None
    for info in meta['parts']:
        part = Part(proj, info)
        _, ch = part_changes(part)
        if part.id in pre: part = pre[part.id]
        r = {'id': part.id, 'partition': info['partition'], 'fpsx': os.path.basename(info['fpsx']), 'changes': len(ch)}
        if ch or part.id in pre:
            g = grow_map.get(part.id) or None
            if g is not None:
                try: g = int(str(g), 0)
                except ValueError: raise HTTPError(400, 'grow limit must be a number like 0x0bc80000')
            res, newfp = build_part(part, g, work)
            r.update(res); r['rebuilt'] = True
            replaced[info['fpsx']] = newfp
        else:
            r.update(rebuilt=False, ok=True, checks=[])
        parts_res.append(r)
    ok = all(r['ok'] for r in parts_res)
    # VPL
    vpl = {'file': meta.get('vpl'), 'patched': [], 'missing': meta.get('vpl_missing', [])}
    if meta.get('vpl') and replaced:
        with open(under(proj.src, meta['vpl']), 'rb') as f: vdata = f.read()
        newcrc = {os.path.basename(rel): crc32_file(fp) for rel, fp in replaced.items()}
        vnew, vpl['patched'] = vpl_patch(vdata, newcrc)
        vpl['not_listed'] = sorted(set(newcrc) - {p['file'] for p in vpl['patched']})
        vp = os.path.join(work, os.path.basename(meta['vpl']))
        with open(vp, 'wb') as f: f.write(vnew)
        replaced[meta['vpl']] = vp
    # output
    final_checks = []
    if meta['kind'] == 'zip':
        stem = os.path.splitext(meta['source_name'])[0]
        out_name = '%s-%s.zip' % (stem, proj.name)
        out_path = os.path.join(proj.out, out_name)
        with zipfile.ZipFile(out_path + '.tmp', 'w', zipfile.ZIP_DEFLATED, compresslevel=6) as z:
            for e in meta['entries']:
                zi = zipfile.ZipInfo(e['name'], tuple(e['date']))
                if e['dir']:
                    zi.external_attr = (0o40755 << 16) | 0x10
                    z.writestr(zi, b''); continue
                zi.compress_type = zipfile.ZIP_DEFLATED
                zi.external_attr = 0o644 << 16
                src = replaced.get(e['rel']) or under(proj.src, e['rel'])
                with open(src, 'rb') as s, z.open(zi, 'w', force_zip64=True) as d:
                    shutil.copyfileobj(s, d, CHUNK)
        os.replace(out_path + '.tmp', out_path)
        # verify the zip as a flasher would see it
        with zipfile.ZipFile(out_path) as z:
            final_checks.append(('Zip integrity (all entry CRCs)', z.testzip() is None))
            final_checks.append(('Same file list as the original zip',
                                 [i.filename for i in z.infolist()] == [e['name'] for e in meta['entries']]))
            if meta.get('vpl'):
                crcs = {os.path.basename(i.filename): i.CRC for i in z.infolist() if not i.is_dir()}
                vin = z.read(next(e['name'] for e in meta['entries'] if e['rel'] == meta['vpl']))
                bad = [n for n, c in vpl_entries(vin) if c and n in crcs and int(c, 16) != crcs[n]]
                final_checks.append(('.vpl CRCs match every file in the zip' + (' (mismatch: %s)' % ', '.join(bad) if bad else ''), not bad))
            for rel, fp in replaced.items():
                name = next(e['name'] for e in meta['entries'] if e['rel'] == rel)
                if z.getinfo(name).CRC != crc32_file(fp):
                    final_checks.append(('Rebuilt file stored correctly: ' + name, False))
    else:
        rel = meta['entries'][0]['rel']
        out_name = os.path.basename(rel)
        out_path = os.path.join(proj.out, out_name)
        shutil.copyfile(replaced.get(rel) or under(proj.src, rel), out_path)
    for rel, fp in replaced.items():        # keep rebuilt files available individually
        if os.path.basename(rel) != out_name:
            os.replace(fp, os.path.join(proj.out, os.path.basename(rel)))
    shutil.rmtree(work, ignore_errors=True)
    ok = ok and all(c for _, c in final_checks)
    res = {'time': time.strftime('%Y-%m-%d %H:%M:%S'), 'seconds': round(time.time() - t0, 1),
           'ok': ok, 'parts': parts_res, 'vpl': vpl,
           'checks': [{'name': n, 'ok': bool(c)} for n, c in final_checks],
           'output': {'name': out_name, 'size': os.path.getsize(out_path), 'md5': md5_file(out_path),
                      'kind': meta['kind'], 'unchanged': not replaced},
           'files': sorted(os.path.basename(r) for r in replaced if not r.lower().endswith('.vpl'))}
    res['e7_hid_disabled'] = hid_state(proj)
    res['e7_mms_push_blocked'] = mms_push_state(proj)
    res['e7_mms_feature_off'] = mms_feature_state(proj)
    ls = lock_state(proj)
    res['lockscreen'] = None if ls is None else {'on': ls['on'], 'current': ls.get('current'), 'built': ls.get('built'),
                                                 'clock': ls.get('clock'), 'keylock': ls.get('keylock'), 'wipe': ls.get('wipe')}
    rm = restart_state(proj)
    res['restart_menu'] = None if rm is None else rm['on']
    res['popups_off'] = popups_off(proj, rm)
    res['preinstall'] = pre_res
    res['version'] = stamp
    meta['last_build'] = res
    proj.save_meta()
    return res


# ------------------------------------------------------------------ API handlers
def api_firmware(h, q):
    res = []
    for root, dirs, files in os.walk(FW):
        rr = os.path.realpath(root)
        depth = 0 if rr == FW else os.path.relpath(rr, FW).count(os.sep) + 1
        dirs[:] = [x for x in sorted(dirs) if not x.startswith('.')
                   and os.path.realpath(os.path.join(root, x)) != WS and depth < 4]
        for fn in sorted(files):
            if fn.lower().endswith(('.fpsx', '.zip')):
                fp = os.path.join(root, fn)
                res.append({'path': os.path.relpath(fp, FW), 'size': os.path.getsize(fp)})
    res.sort(key=lambda x: (not x['path'].lower().endswith('.zip'), x['path'].lower()))
    h.send_json(res)


def api_projects(h, q):
    res = []
    if os.path.isdir(WS):
        for n in sorted(os.listdir(WS)):
            mp = os.path.join(WS, n, 'meta.json')
            if os.path.isfile(mp):
                m = jload(mp)
                res.append({'name': n, 'source_name': m.get('source_name'), 'kind': m.get('kind'),
                            'parts': [p['id'] for p in m.get('parts', [])], 'created': m.get('created')})
    h.send_json(res)


def api_create_from_fw(h, q):
    body = h.body_json()
    proj = Project(body.get('name', ''), must=False)
    rel = body.get('firmware', '')
    src = os.path.realpath(os.path.join(FW, rel))
    if not src.startswith(FW + os.sep) or not os.path.isfile(src): raise HTTPError(400, 'bad firmware path')
    with LOCK:
        if os.path.exists(proj.d): raise HTTPError(409, 'a project with that name exists')
        os.makedirs(proj.d)
        tmp = os.path.join(proj.d, 'upload.tmp')
        shutil.copyfile(src, tmp)
        meta = create_project(proj, tmp, os.path.basename(src), rel)
    h.send_json({'name': meta['name'], 'parts': [p['id'] for p in meta['parts']]})


def api_create_from_upload(h, q, name):
    proj = Project(name, must=False)
    fn = os.path.basename(q.get('filename', '').replace('\\', '/'))
    if not fn.lower().endswith(('.zip', '.fpsx')): raise HTTPError(400, 'upload a firmware .zip or a .fpsx file')
    with LOCK:
        if os.path.exists(proj.d): raise HTTPError(409, 'a project with that name exists')
        os.makedirs(proj.d)
        tmp = os.path.join(proj.d, 'upload.tmp')
        try: h.stream_body_to(tmp)
        except Exception: shutil.rmtree(proj.d, ignore_errors=True); raise
        meta = create_project(proj, tmp, fn, 'upload: ' + fn)
    h.send_json({'name': meta['name'], 'parts': [p['id'] for p in meta['parts']]})


def api_delete_project(h, q, name):
    proj = Project(name)
    with LOCK: shutil.rmtree(proj.d)
    h.send_json({'ok': True})


def ecom_orig(part):
    folder, manifest = orig_files(part)
    entry = orig_lookup(manifest).get('/' + e7hid.REL.lower())
    if not entry:
        raise HTTPError(409, 'Original catalog is missing')
    with open(os.path.join(folder, 'files', store_of(*entry)), 'rb') as f:
        return f.read()


def ecom_state(proj):
    """set of e7hid.DROPS keys removed from the ROFS1 ECom catalog; None when not offered (unverified core/catalog)"""
    if not any(p['id'] == 'rofs1' for p in proj.meta['parts']):
        return None
    part = proj.part('rofs1')
    if not os.path.basename(part.orig).startswith('RM-626_'):
        return None
    try:
        d, f = locate(part.man(), rom_parts(e7hid.REL))
        if f.get('hidden') or store_of(d, f) != e7hid.REL:
            return None
        with open(part.disk(e7hid.REL), 'rb') as src:
            current = src.read()
        original = ecom_orig(part)
        if hashlib.sha256(original).hexdigest() != e7hid.CATALOG:
            return None
        sel = e7hid.selection(e7hid.split(current)[0], original)
        if sel is None:
            return None
        key = (os.path.getsize(part.orig), os.path.getmtime(part.orig))
        if _CORE_OK.get(part.orig) != key:
            with open(part.orig, 'rb') as src:
                sha = hashlib.sha256()
                for chunk in iter(lambda: src.read(CHUNK), b''):
                    sha.update(chunk)
            if sha.hexdigest() != e7hid.CORE:
                return None
            _CORE_OK[part.orig] = key
    except (HTTPError, FileNotFoundError, ValueError):
        return None
    return sel


_CORE_OK = {}


def hid_state(proj):
    sel = ecom_state(proj)
    return None if sel is None else 'hid' in sel


def mms_push_state(proj):
    sel = ecom_state(proj)
    return None if sel is None else 'mms' in sel


FEATURES_ROFS1_MD5 = 'b5385a83fc2e0afb93dfaa8da9e20ac8'   # Z:\private\10205054\features.dat, 111.040.1511 core


def mms_feature_files(proj):
    """(part, manifest, (dir, file), stock bytes) for ROFS1's own features.dat, or None when not offered"""
    if not any(p['id'] == 'rofs1' for p in proj.meta['parts']):
        return None
    part = proj.part('rofs1')
    if not os.path.basename(part.orig).startswith('RM-626_'):
        return None
    rel = components.FEATURES_DAT.lstrip('/').lower()
    if part.orig_index().get(rel, {}).get('md5') != FEATURES_ROFS1_MD5:
        return None
    od, om = orig_files(part)
    od_f = orig_lookup(om).get(components.FEATURES_DAT.lower())
    if not od_f:
        return None
    with open(os.path.join(od, 'files', store_of(*od_f)), 'rb') as fh:
        stock = fh.read()
    m = part.man()
    try: df = locate(m, rom_parts(components.FEATURES_DAT))
    except HTTPError: return None
    if df[1].get('hidden'):
        return None
    return part, m, df, stock


def mms_feature_state(proj):
    """MMS feature flag cleared in ROFS1's own features.dat: True / False, None when not offered or changed by something else"""
    got = mms_feature_files(proj)
    if got is None:
        return None
    part, m, df, stock = got
    with open(part.disk(store_of(*df)), 'rb') as fh:
        cur = fh.read()
    if cur == stock:
        return False
    return True if cur == components.features_build(stock, {components.KFEATURE_MMS: False}, keep_ranges=True) else None


def api_e7_mms_feature(h, q, name):
    off = h.body_json().get('off')
    if type(off) is not bool:
        raise HTTPError(400, 'Expected off: true or false')
    with LOCK:
        proj = Project(name)
        if mms_feature_state(proj) is None:
            raise HTTPError(409, 'ROFS1 features.dat is not the one from the 111.040.1511 core')
        part, m, df, stock = mms_feature_files(proj)
        data = components.features_build(stock, {components.KFEATURE_MMS: False}, keep_ranges=True) if off else stock
        op_put(part, m, rom_parts(components.FEATURES_DAT), lambda dst: open(dst, 'wb').write(data))
        part.save_man(m)
    h.send_json({'off': off})


def ecom_set(proj, key, off):
    """take plugin `key` (e7hid.DROPS) out of the ROFS1 catalog, or put it back; keeps the other choices"""
    sel = ecom_state(proj)
    if sel is None:
        raise HTTPError(409, 'E7 core or ECom registry has changed. Reload the project.')
    want = (sel | {key}) if off else (sel - {key})
    if want == sel:
        return
    part = proj.part('rofs1')
    original = ecom_orig(part)
    try: data = e7hid.join(e7hid.catalog(original, want) if want else original, ecom_added(part))
    except ValueError as e: raise HTTPError(409, str(e))
    ecom_write(part, data)


def ecom_added(part):
    """the body of the record of our own Settings plugin in the ROFS1 catalog, or None"""
    with open(part.disk(e7hid.REL), 'rb') as f:
        return e7hid.split(f.read())[1]


def ecom_add(proj, body):
    """register our own Settings plugin (None: take it out); keeps the plugins dropped by ecom_set"""
    part = proj.part('rofs1')
    if ecom_state(proj) is None:
        if body is None: return          # not offered here, so never added
        raise HTTPError(409, 'The ECom registry is not the one from the 111.040.1511 core')
    with open(part.disk(e7hid.REL), 'rb') as f: current = f.read()
    try: data = e7hid.join(e7hid.split(current)[0], body)
    except ValueError as e: raise HTTPError(409, str(e))
    if data != current: ecom_write(part, data)


def ecom_write(part, data):
    dst = part.disk(e7hid.REL)
    with tempfile.NamedTemporaryFile(dir=part.d, delete=False) as tmp:
        tmp.write(data)
    os.replace(tmp.name, dst)


def api_e7_hid(h, q, name):
    disabled = h.body_json().get('disabled')
    if type(disabled) is not bool:
        raise HTTPError(400, 'Expected a boolean HID selection')
    with LOCK:
        ecom_set(Project(name), 'hid', disabled)
    h.send_json({'disabled': disabled})


def api_e7_mms_push(h, q, name):
    blocked = h.body_json().get('blocked')
    if type(blocked) is not bool:
        raise HTTPError(400, 'Expected a boolean MMS selection')
    with LOCK:
        ecom_set(Project(name), 'mms', blocked)
    h.send_json({'blocked': blocked})


def lock_state(proj):
    """restyled lock-code screen (lockscreen.py): None when not offered for this project"""
    if not any(p['id'] == 'rofs1' for p in proj.meta['parts']):
        return None
    part = proj.part('rofs1')
    if not os.path.basename(part.orig).startswith('RM-626_'):
        return None
    idx = part.orig_index()
    if any(idx.get(p.lstrip('/').lower(), {}).get('md5') != want for p, want in lockscreen.STOCK.items()):
        return None
    m = part.man()
    have = {(d['path'] + f['name']).lower(): (d, f) for d in m['dirs'] for f in d['files'] if not f.get('hidden')}
    for p in lockscreen.STOCK:
        if p.lower() not in have:
            return {'on': False, 'error': '%s was removed from ROFS1' % p.rsplit('/', 1)[1]}
    disk = lambda p: part.disk(store_of(*have[p.lower()]))
    on = lockscreen.DLL.lower() in have
    cur = {}
    for p in lockscreen.STOCK:
        with open(disk(p), 'rb') as f: cur[p] = f.read()
    st = {'on': on, 'info': lockscreen.INFO, 'error': lockscreen.available(),
          'auto': lockscreen.can_compile(), 'stale': lockscreen.stale(), 'clocks': lockscreen.CLOCKS, 'clock': 'sans',
          'keylock': on and md5_bytes(cur[lockscreen.AUTOLOCK]) != lockscreen.AUTOLOCK_STOCK_MD5,
          'keylock_info': lockscreen.KEYLOCK_INFO,
          'wipe': 'off', 'wipes': lockscreen.WIPES, 'wipe_info': lockscreen.WIPE_INFO,
          'erase_info': lockscreen.ERASE_INFO}
    if lockscreen.INI.lower() in have:
        with open(disk(lockscreen.INI), 'rb') as f: ini = f.read()
        st['clock'] = lockscreen.ini_clock(ini)
        if on and lockscreen.WIPE_CENREP.lower() in have: st['wipe'] = lockscreen.ini_wipe(ini)
    if not on:
        for p, md5 in lockscreen.STOCK.items():
            if md5_bytes(cur[p]) != md5:
                st['error'] = '%s in ROFS1 was changed by something else' % p.rsplit('/', 1)[1]
        return st
    if st['error'] or not os.path.isfile(lockscreen.DLL_BUILT):
        return st
    st['built'] = lockscreen.built_info()
    want = lockscreen.payload(lock_stocks(part, cur), lambda b: e32decomp.decompress(b)[0], st['keylock'], st['wipe'])
    # an older build patched SecUi.dll only: not current, so the build card asks to re-apply
    for p in want:
        if p not in cur and p.lower() in have:
            with open(disk(p), 'rb') as f: cur[p] = f.read()
    st['current'] = all(cur.get(p) == want[p] for p in want) and lockscreen.OLD_GSPLUGIN.lower() not in have
    return st


def md5_bytes(b): return hashlib.md5(b).hexdigest()


def lock_stocks(part, cur):
    """{path: current bytes} -> {path: stock bytes} for lockscreen.STOCK: the file on disk if
    untouched, else the one from the original image"""
    out = {}
    lookup = None
    for p, md5 in lockscreen.STOCK.items():
        if md5_bytes(cur[p]) == md5:
            out[p] = cur[p]
            continue
        if lookup is None:
            od, om = orig_files(part)
            lookup = orig_lookup(om)
        d, f = lookup[p.lower()]
        with open(os.path.join(od, 'files', store_of(d, f)), 'rb') as fh:
            out[p] = fh.read()
    return out


def lock_apply(proj, on, clock=None, keylock=None, wipe=None):
    """put the restyled screen into ROFS1 (compiling secuistyle.dll first if its source changed),
    or the stock SecUi.dll back; returns the compile log ('' when nothing was compiled)"""
    st = lock_state(proj)
    if st is None:
        raise HTTPError(409, 'This project has no 111.040.1511 core with the stock SecUi.dll, SCPClient.dll and autolock.exe')
    log = ''
    if on and st.get('auto') and st.get('stale'):
        try: log = lockscreen.compile_dll()
        except RuntimeError as e: raise HTTPError(500, str(e))
        st = lock_state(proj)
    if on and st.get('error'):
        raise HTTPError(409, st['error'])
    clock = clock or st.get('clock') or 'sans'
    keylock = st.get('keylock', False) if keylock is None else bool(keylock)
    wipe = wipe or st.get('wipe') or 'off'
    if wipe not in lockscreen.WIPES:
        raise HTTPError(400, 'wipe must be one of ' + ', '.join(lockscreen.WIPES))
    if clock not in lockscreen.CLOCKS:
        raise HTTPError(400, 'clock must be one of ' + ', '.join(lockscreen.CLOCKS))
    part = proj.part('rofs1')
    m = part.man()
    cur = {}
    for p in lockscreen.STOCK:
        d, f = locate(m, rom_parts(p))
        with open(part.disk(store_of(d, f)), 'rb') as fh: cur[p] = fh.read()
    stocks = lock_stocks(part, cur)
    if on:
        want = lockscreen.payload(stocks, lambda b: e32decomp.decompress(b)[0], keylock, wipe)
        want = dict(want, **{lockscreen.INI: lockscreen.ini_bytes(clock, keylock, wipe)})
        if wipe != 'off': want[lockscreen.WIPE_CENREP] = lockscreen.wipe_cenrep()
        for path, data in want.items():
            op_put(part, m, rom_parts(path), lambda dst, data=data: open(dst, 'wb').write(data))
    else:
        for p, data in stocks.items():
            op_put(part, m, rom_parts(p), lambda dst, data=data: open(dst, 'wb').write(data))
    ecom_add(proj, None)                 # an earlier version had its rows in a plugin of its own
    extra = (lockscreen.WIPE_CENREP, lockscreen.WIPE_EXE, lockscreen.WIPE_RSC)
    for path in (lockscreen.DLL, lockscreen.INI, lockscreen.OLD_GSPLUGIN) + extra:
        if on and path != lockscreen.OLD_GSPLUGIN and (path not in extra or wipe != 'off'): continue
        dd = find_dir(m, rom_parts(path)[:-1])
        if dd and find_file(dd, rom_parts(path)[-1], False):
            op_delete(part, m, rom_parts(path), False)
    spare_file(proj, part, m, on and wipe != 'off')
    part.save_man(m)
    return log


def spare_file(proj, part, m, out):
    """make room in ROFS1 (it has under 1 KB free): take out a stock file that the project's ROFS3 hides or
    replaces, so the phone never reads it; put it back when the room is not needed or ROFS3 stopped doing so"""
    parts = rom_parts(lockscreen.SPARE)
    dd = find_dir(m, parts[:-1])
    there = dd and find_file(dd, parts[-1], False)
    if out and any(p['id'] == 'rofs3' for p in proj.meta['parts']):
        d3 = find_dir(proj.part('rofs3').man(), parts[:-1])
        out = bool(d3 and find_file(d3, parts[-1]))
    else:
        out = False
    if out and there:
        op_delete(part, m, parts, False)
    elif not out and not there:
        od, om = orig_files(part)
        got = orig_lookup(om).get(lockscreen.SPARE.lower())
        if got:
            with open(os.path.join(od, 'files', store_of(*got)), 'rb') as f: data = f.read()
            op_put(part, m, parts, lambda dst: open(dst, 'wb').write(data))


def api_lockscreen(h, q, name):
    b = h.body_json()
    on = b.get('on')
    if type(on) is not bool:
        raise HTTPError(400, 'Expected on: true or false')
    with LOCK:
        proj = Project(name)
        kl = b.get('keylock')
        if kl is not None and type(kl) is not bool:
            raise HTTPError(400, 'keylock must be true or false')
        wp = b.get('wipe')
        if wp is not None and type(wp) is not str:
            raise HTTPError(400, 'wipe must be off, dry or real')
        log = lock_apply(proj, on, b.get('clock'), kl, wp)
        st = lock_state(proj)
    st['compiled'] = bool(log)
    h.send_json(st)


def restart_state(proj):
    """"Restart" in the power key menu (sysaprestart.py): None when not offered for this project"""
    if not any(p['id'] == 'rofs1' for p in proj.meta['parts']):
        return None
    part = proj.part('rofs1')
    if not os.path.basename(part.orig).startswith('RM-626_'):
        return None
    rel = sysaprestart.PATH.lstrip('/').lower()
    if part.orig_index().get(rel, {}).get('md5') != sysaprestart.STOCK_MD5:
        return None
    m = part.man()
    have = {(d['path'] + f['name']).lower(): (d, f) for d in m['dirs'] for f in d['files'] if not f.get('hidden')}
    st = {'on': False, 'notes': [], 'info': sysaprestart.INFO, 'error': None}
    key = sysaprestart.PATH.lower()
    if key not in have:
        st['error'] = 'sysap.exe was removed from ROFS1'
        return st
    with open(part.disk(store_of(*have[key])), 'rb') as f: cur = f.read()
    try: got = sysaprestart.state(cur, restart_stock(part), lambda b: e32decomp.decompress(b)[0])
    except Exception as e:
        st['error'] = str(e)
        return st
    if got is None: st['error'] = SYSAP_FOREIGN
    else:
        st['on'], st['notes'] = got[0], sorted(got[1])
        st['error'] = restart_unavailable()
    return st


SYSAP_FOREIGN = 'sysap.exe in ROFS1 was changed by something else'


def restart_unavailable():
    if not os.path.isfile(os.path.join(lockscreen.SRC, 'e32bytepair.py')):
        return 'firmware/lockscreen (the ROFS1 compressor) is not reachable from the editor (%s)' % lockscreen.SRC
    return None


def restart_stock(part):
    od, om = orig_files(part)
    d, f = orig_lookup(om)[sysaprestart.PATH.lower()]
    with open(os.path.join(od, 'files', store_of(d, f)), 'rb') as fh:
        return fh.read()


def sysap_apply(proj, restart=None, notes=None):
    """write ROFS1 sysap.exe with "Restart" and/or pop-ups off; None keeps that half as it is"""
    st = restart_state(proj)
    if st is None:
        raise HTTPError(409, 'This project has no 111.040.1511 core with the stock sysap.exe')
    restart = st['on'] if restart is None else restart
    notes = set(st['notes'] if notes is None else notes)
    if st['error'] and (restart or notes or st['error'] != SYSAP_FOREIGN):
        raise HTTPError(409, st['error'])
    part = proj.part('rofs1')
    data = restart_stock(part)
    if restart or notes:
        data = sysaprestart.payload(data, lambda b: e32decomp.decompress(b)[0], lockscreen._mod('e32bytepair').compress,
                                    restart, notes)
    m = part.man()
    op_put(part, m, rom_parts(sysaprestart.PATH), lambda dst: Path(dst).write_bytes(data))
    part.save_man(m)


def popup_bin_stock(part, p):
    od, om = orig_files(part)
    d, f = orig_lookup(om)[p['path'].lower()]
    with open(os.path.join(od, 'files', store_of(d, f)), 'rb') as fh: return fh.read()


_popup_bins = {}


def popup_bin_payload(part, p):
    """stored (compressed) ROFS1 file with the pop-up skipped"""
    if p['id'] not in _popup_bins:
        raw = e32decomp.decompress(popup_bin_stock(part, p))[0]
        _popup_bins[p['id']] = lockscreen._mod('e32bytepair').compress(tweaks.bin_patch(raw, p))
    return _popup_bins[p['id']]


def popup_bins_state(proj):
    """{id: {hidden, error}} for tweaks.POPUP_BINS; only files that are the known ones in this project's core"""
    if not any(x['id'] == 'rofs1' for x in proj.meta['parts']): return {}
    part = proj.part('rofs1')
    if not os.path.basename(part.orig).startswith('RM-626_'): return {}
    idx, have, out = part.orig_index(), orig_lookup(part.man()), {}
    for p in tweaks.POPUP_BINS:
        if idx.get(p['path'].lstrip('/').lower(), {}).get('md5') != p['md5']: continue
        st = out[p['id']] = {'hidden': False, 'error': restart_unavailable()}
        at, name = have.get(p['path'].lower()), p['path'].rsplit('/', 1)[1]
        if not at or at[1].get('hidden'): st['error'] = '%s was removed from ROFS1' % name; continue
        with open(part.disk(store_of(*at)), 'rb') as f: cur = f.read()
        if md5_bytes(cur) == p['md5'] or st['error']: continue
        if cur == popup_bin_payload(part, p): st['hidden'] = True
        else: st['error'] = '%s in ROFS1 was changed by something else' % name
    return out


def popup_bin_apply(proj, p, hide):
    st = popup_bins_state(proj).get(p['id'])
    if not st or st['error']: raise HTTPError(409, st['error'] if st else 'This project has no 111.040.1511 core')
    part = proj.part('rofs1'); m = part.man()
    data = popup_bin_payload(part, p) if hide else popup_bin_stock(part, p)
    op_put(part, m, rom_parts(p['path']), lambda dst: Path(dst).write_bytes(data))
    part.save_man(m)


def popups_off(proj, menu):
    """ids of the ROFS1 pop-ups that are hidden; menu = restart_state(proj)"""
    bins = popup_bins_state(proj)
    if menu is None and not bins: return None
    return (menu['notes'] if menu else []) + [k for k, s in bins.items() if s['hidden']]


def api_restart_menu(h, q, name):
    on = h.body_json().get('on')
    if type(on) is not bool:
        raise HTTPError(400, 'Expected on: true or false')
    with LOCK:
        proj = Project(name)
        sysap_apply(proj, restart=on)
        st = restart_state(proj)
    h.send_json(st)


def api_project(h, q, name):
    proj = Project(name)
    meta = dict(proj.meta); meta.pop('entries', None)
    with LOCK:
        meta['e7_hid_disabled'] = hid_state(proj)
        meta['e7_mms_push_blocked'] = mms_push_state(proj)
        meta['e7_mms_feature_off'] = mms_feature_state(proj)
        meta['lockscreen'] = lock_state(proj)
        meta['restart_menu'] = restart_state(proj)
        meta['popups_off'] = popups_off(proj, meta['restart_menu'])
        meta['preinstall'] = pre_state(proj)
        meta['version_text'] = (version_text(proj)[1] or {}).get('text')
        meta['change_counts'] = {p['id']: len(part_changes(Part(proj, p))[1]) for p in proj.meta['parts']}
    h.send_json(meta)


def api_reset(h, q, name, pid):
    part = Project(name).part(pid)
    with LOCK:
        shutil.rmtree(part.rofs, ignore_errors=True)
        with contextlib.redirect_stdout(io.StringIO()):
            rofstool.unpack(part.orig_img, part.rofs)
        ip = os.path.join(part.d, 'imports.json')
        if os.path.exists(ip): os.remove(ip)
    h.send_json({'ok': True})


def api_tree(h, q, name, pid):
    part = Project(name).part(pid)
    with LOCK:
        m, ch = part_changes(part)
        cur = scan(part, m)
    status = {c['path'].lower() + ('|h' if c['kind'] == 'hide' else ''): c['kind'] for c in ch}
    nodes = {}
    for d in m['dirs']:
        nm = d['path'].rstrip('/').rsplit('/', 1)[-1] if d['path'] != '/' else ''
        nodes[d['path']] = {'name': nm, 'path': d['path'], 'dirs': [], 'files': []}
    sizes = {v['path']: v['size'] for v in cur.values() if not v.get('hidden')}
    data_bytes = nfiles = nhidden = 0
    for d in m['dirs']:
        n = nodes[d['path']]
        for s in d['subdirs']:
            n['dirs'].append(nodes[d['path'] + s['name'] + '/'])
        for f in d['files']:
            rp = d['path'] + f['name']
            if f.get('hidden'):
                nhidden += 1
                n['files'].append({'name': f['name'], 'path': rp, 'hidden': True, 'status': status.get(rp.lower() + '|h', '')})
            else:
                nfiles += 1; sz = sizes.get(rp, 0); data_bytes += sz
                n['files'].append({'name': f['name'], 'path': rp, 'size': sz, 'status': status.get(rp.lower(), '')})
    for n in nodes.values():
        n['dirs'].sort(key=lambda x: x['name'].lower()); n['files'].sort(key=lambda x: x['name'].lower())
    h.send_json({'part': part.info, 'tree': nodes['/'], 'changes': ch,
                 'stats': {'files': nfiles, 'hidden': nhidden, 'dirs': len(m['dirs']), 'data_bytes': data_bytes}})


def api_info(h, q, name, pid):
    part = Project(name).part(pid)
    parts = rom_parts(q.get('path'))
    with LOCK:
        d, f = locate(part.man(), parts)
        res = {'path': d['path'] + f['name'], 'hidden': bool(f.get('hidden'))}
        if not f.get('hidden'):
            fp = part.disk(store_of(d, f))
            with open(fp, 'rb') as fh: b = fh.read(3 << 20)
            st = os.stat(fp)
            res.update(size=st.st_size, md5=md5_of(fp, st), e32=e32info(b), head=b[:512].hex())
            res['text'] = decode_text(b) if st.st_size <= 2 << 20 else None
    h.send_json(res)


def api_raw_get(h, q, name, pid):
    part = Project(name).part(pid)
    with LOCK:
        d, f = locate(part.man(), rom_parts(q.get('path')))
        if f.get('hidden'): raise HTTPError(404, 'hidden entry has no data')
        fp = part.disk(store_of(d, f))
    h.send_file(fp, f['name'])


def api_raw_put(h, q, name, pid):
    part = Project(name).part(pid)
    parts = rom_parts(q.get('path'))
    with LOCK:
        m = part.man()
        tmp = os.path.join(part.d, '.upload.tmp')
        h.stream_body_to(tmp)
        path = op_put(part, m, parts, lambda dst: os.replace(tmp, dst))
        part.save_man(m)
    h.send_json({'ok': True, 'path': path})


def api_text_save(h, q, name, pid):
    part = Project(name).part(pid)
    b = h.body_json()
    data = encode_text(b.get('text', ''), b.get('encoding', 'utf-8'), b.get('bom', ''), bool(b.get('crlf')))
    with LOCK:
        m = part.man()

        def w(dst):
            with open(dst, 'wb') as fh: fh.write(data)
        path = op_put(part, m, rom_parts(b.get('path')), w)
        part.save_man(m)
    h.send_json({'ok': True, 'path': path, 'size': len(data)})


def api_op(h, q, name, pid):
    part = Project(name).part(pid)
    b = h.body_json()
    op = b.get('op'); parts = rom_parts(b.get('path'))
    with LOCK:
        m = part.man()
        if op == 'mkdir':
            if not parts: raise HTTPError(400, 'empty path')
            find_dir(m, parts, create=True); msg = 'folder created'
        elif op == 'rmdir': msg = op_rmdir(part, m, parts)
        elif op == 'delete': msg = op_delete(part, m, parts, bool(b.get('mask')))
        elif op == 'hide': msg = op_hide(part, m, parts)
        elif op == 'unhide':
            d, f = locate(m, parts)
            if not f.get('hidden'): raise HTTPError(400, 'not a hidden entry')
            d['files'].remove(f); msg = 'hidden entry removed'
        elif op == 'rename': msg = op_rename(part, m, parts, b.get('new', ''))
        elif op == 'restore': msg = op_restore(part, m, parts)
        else: raise HTTPError(400, 'unknown op')
        part.save_man(m)
    h.send_json({'ok': True, 'msg': msg})


# ------------------------------------------------------------------ simple mode (language packs)
LANG_TXT = '/resource/Bootdata/languages.txt'


def orig_files(part):
    """original image unpacked once (read-only cache) -> (dir, manifest)"""
    d = os.path.join(part.d, 'orig_unpacked')
    if not os.path.exists(os.path.join(d, 'manifest.json')):
        shutil.rmtree(d, ignore_errors=True)
        with contextlib.redirect_stdout(io.StringIO()):
            rofstool.unpack(part.orig_img, d)
    return d, jload(os.path.join(d, 'manifest.json'))


def orig_lookup(om):
    return {(d['path'] + f['name']).lower(): (d, f) for d in om['dirs'] for f in d['files'] if not f.get('hidden')}


def comp_state(part):
    od, om = orig_files(part)
    ol = orig_lookup(om)
    sizes = {k: os.path.getsize(os.path.join(od, 'files', store_of(d, f))) for k, (d, f) in ol.items()}
    lt = ol.get(LANG_TXT.lower())
    txt = ''
    if lt:
        with open(os.path.join(od, 'files', store_of(*lt)), 'rb') as fh: t = decode_text(fh.read())
        txt = t['text'] if t else ''
    det = components.detect([d['path'] + f['name'] for d, f in ol.values()], txt)
    m = part.man()
    present = set(p.lower() for p in components.files_of(m))
    cur_txt = ''
    try:
        d, f = locate(m, rom_parts(LANG_TXT))
        if not f.get('hidden'):
            with open(part.disk(store_of(d, f)), 'rb') as fh: t = decode_text(fh.read())
            cur_txt = t['text'] if t else ''
    except HTTPError:
        pass
    cur_codes, cur_default = components.read_languages(cur_txt)
    return det, sizes, present, (cur_codes, cur_default), ol, od


def orig_index_paths(part):
    return [v['path'] for v in part.orig_index().values() if not v.get('hidden')]


def layer_no(pid):
    m = re.match(r'rofs(\d)$', pid)
    return int(m.group(1)) if m else None


def imports_of(part):
    """{dll base name: set(importer file names)} for every E32 image in part's sys/bin (cached)"""
    cp = os.path.join(part.d, 'imports_cache.json')
    cache = jload(cp) if os.path.exists(cp) else {}
    m = part.man()
    new, dirty = {}, False
    for d in m['dirs']:
        if d['path'].lower() != '/sys/bin/': continue
        for f in d['files']:
            if f.get('hidden'): continue
            fp = part.disk(store_of(d, f))
            st = os.stat(fp)
            k = f['name'].lower()
            c = cache.get(k)
            if not c or c['size'] != st.st_size or c['mtime'] != st.st_mtime_ns:
                c = {'size': st.st_size, 'mtime': st.st_mtime_ns, 'imports': e32_imports(fp)}; dirty = True
            new[k] = c
    if dirty or len(new) != len(cache): jsave(cp, new)
    res = {}
    for k, c in new.items():
        for dll in c['imports']: res.setdefault(dll, set()).add(k)
    return res


def e32_imports(fp):
    with open(fp, 'rb') as fh: b = fh.read()
    if len(b) < 0x80 or b[16:20] != b'EPOC': return []
    try:
        img = e32decomp.decompress(b)[0]
        imp_off, refs = struct.unpack_from('<I', img, 0x6c)[0], struct.unpack_from('<I', img, 0x54)[0]
        if not imp_off: return []
        out, p = [], imp_off + 4
        for _ in range(refs):
            no, c = struct.unpack_from('<Ii', img, p); p += 8 + 4 * c
            nm = img[imp_off + no:].split(b'\0')[0].decode('latin1').split('{')[0].split('.')[0].lower()
            out.append(nm)
        return out
    except Exception:
        return ['?unreadable']


def app_state(proj, part):
    """apps mode for the top layer: candidates from the lower layers' files"""
    lower = lower_parts_of(proj, part)
    paths, imports = [], {}
    for lp in lower:
        paths += orig_index_paths(lp)
        for k, v in imports_of(lp).items(): imports.setdefault(k, set()).update(v)
    cands = components.app_candidates(paths)
    apps = {}
    scripts = {}
    for k, c in cands.items():
        targets, kept = components.app_targets(c, imports)
        edits = []
        for sp, line in c['edits']:
            if sp not in scripts: scripts[sp] = lower_text(lower, sp)
            if scripts[sp] and components.has_line(scripts[sp]['text'], line): edits.append((sp, line))
        if c['edits'] and not edits: continue           # this firmware has no such script line
        apps[k] = dict(name=c['name'], group=c['group'], note=c['note'], targets=targets, kept_dlls=kept, edits=edits,
                       app=c.get('app'), info=c.get('info', ''))
    # entries the original top layer already hides (e.g. Reborn's FM transmitter removal)
    orig_hidden = [v['path'] for v in part.orig_index().values() if v.get('hidden')]
    if orig_hidden:
        fm = any('fmtx' in p.lower() for p in orig_hidden)
        apps['_orig'] = dict(name='FM transmitter' if fm else 'Files hidden by this firmware',
                             group='Removed by the CFW', note='',
                             targets=sorted(set(orig_hidden), key=str.lower), kept_dlls=[], edits=[])
    m = part.man()
    hidden_now = set((d['path'] + f['name']).lower() for d in m['dirs'] for f in d['files'] if f.get('hidden'))
    deleted_now = lower_deleted(lower)
    over = {sp: top_text(part, m, sp) for sp in scripts}
    for a in apps.values():
        # widgets don't decide the tick: an app removed before widgets were part of it still shows as removed,
        # and the next Apply hides its widgets too
        ts = [t for t in a['targets'] if not components.is_widget_path(t)] or a['targets']
        gone = [t.lower() in hidden_now or t.lower() in deleted_now for t in ts]
        a['removed'] = all(gone) and \
            all(over[sp] is not None and not components.has_line(over[sp]['text'], ln) for sp, ln in a['edits'])
        a['deleted'] = sum(t.lower() in deleted_now for t in a['targets'])
    # menu layout entries (by app UID, read from each app's registration file)
    menu = lower_text(lower, components.MENU_XML)
    in_menu = components.menu_uids(menu['text']) if menu else set()
    mans = {lp.id: lp.man() for lp in lower}
    for a in apps.values():
        a['menu'] = []
        for t in a['targets']:
            if not t.lower().startswith('/private/10003a3f/import/apps/'): continue
            b = lower_head(lower, mans, t)
            if b and len(b) >= 12:
                u = struct.unpack_from('<I', b, 8)[0]
                if u in in_menu and u not in a['menu']: a['menu'].append(u)
    return apps, [lp.id for lp in lower], scripts


def lower_head(lower, mans, path, n=16):
    """first bytes of a file in the highest lower layer that has it"""
    parts = rom_parts(path)
    for lp in sorted(lower, key=lambda p: -layer_no(p.id)):
        d = find_dir(mans[lp.id], parts[:-1])
        f = d and find_file(d, parts[-1], False)
        if f:
            with open(lp.disk(store_of(d, f)), 'rb') as fh: return fh.read(n)
    return None


def lower_parts_of(proj, part):
    return [Part(proj, p) for p in proj.meta['parts']
            if layer_no(p['id']) is not None and layer_no(p['id']) < layer_no(part.id)]


def url_scan(lower):
    """-> {path: base} for lower-layer files holding firmware-author URLs; base = {'kind','text'|'raw','urls'}"""
    out = {}
    for lp in sorted(lower, key=lambda p: -layer_no(p.id)):          # higher layer wins
        m = lp.man()
        for d in m['dirs']:
            for f in d['files']:
                rp = d['path'] + f['name']
                if f.get('hidden') or not components.URL_FILES.search(rp) or rp.lower() in {k.lower() for k in out}:
                    continue
                fp = lp.disk(store_of(d, f))
                if os.path.getsize(fp) > 2 << 20: continue
                with open(fp, 'rb') as fh: raw = fh.read()
                if rp.lower().endswith('.wgz'):
                    try:
                        z = zipfile.ZipFile(io.BytesIO(raw))
                        urls = [u for n in z.namelist() if re.search(r'\.(html?|js|plist|xml)$', n, re.I)
                                for u in components.urls_in(z.read(n).decode('utf-8', 'replace'))]
                    except zipfile.BadZipFile:
                        continue
                    if urls: out[rp] = {'kind': 'wgz', 'raw': raw, 'urls': urls, 'part': lp.id}
                else:
                    t = decode_text(raw)
                    urls = components.urls_in(t['text']) if t else []
                    if urls: out[rp] = dict(t, kind='text', urls=urls, part=lp.id)
    return out


def wgz_replace(raw, edits):
    zin = zipfile.ZipFile(io.BytesIO(raw))
    buf = io.BytesIO()
    with zipfile.ZipFile(buf, 'w') as zout:
        for info in zin.infolist():
            data = zin.read(info)
            if re.search(r'\.(html?|js|plist|xml)$', info.filename, re.I):
                try:
                    t = data.decode('utf-8')
                    data = components.replace_urls(t, edits).encode('utf-8')
                except UnicodeDecodeError:
                    pass
            zout.writestr(info, data)
    return buf.getvalue()


def url_rows(scan):
    """-> {row key: row}. One row per (address, service): the same stand-in address used by several
    services, or a home page that is also a bookmark, gets one row each, so each gets its own safe modes."""
    rows = {}
    for p in sorted(scan, key=str.lower):
        g, glabel, ghint = components.url_group(p)
        for u in dict.fromkeys(scan[p]['urls']):
            k = '%s#%s' % (u, g)
            r = rows.get(k)
            if not r:
                label, hint = components.url_label(u)
                if glabel: label, hint = glabel, ghint or hint
                elif g == 'bookmark': label, hint = 'Bookmark: ' + re.sub(r'\s*\(bookmark\)$', '', label), 'One of the default browser bookmarks.'
                elif g == 'feed' and not label.startswith('News feed'): label = 'News feed: ' + label
                modes, why = components.url_modes(g)
                r = rows[k] = dict(key=k, url=u, group=g, label=label, hint=hint, modes=modes, why=why, files=[])
            r['files'].append(p)
    for r in rows.values():           # files-based fallback label for unnamed addresses
        if r['group'] in ('page', 'setting') and r['label'] == components.url_host(r['url']):
            r['label'], r['hint'] = components.url_label(r['url'], r['files'])
    return rows


def url_state(proj, part):
    scan = url_scan(lower_parts_of(proj, part))
    rows = url_rows(scan)
    ep = os.path.join(part.d, 'url_edits.json')
    raw = jload(ep) if os.path.exists(ep) else {}
    edits = {}
    for k, v in raw.items():
        if isinstance(v, str):           # old format: {address: new address} for every file
            for r in rows.values():
                if r['url'] == k: edits[r['key']] = {'mode': 'custom', 'value': v}
        elif k in rows and v.get('mode') in rows[k]['modes'] and v['mode'] != 'keep':
            edits[k] = v
    m = part.man()
    for k in list(edits):                # an edit is live only while its overrides exist
        if all(top_hidden(m, p) for p in rows[k]['files']): continue   # file removed by a checklist choice: keep the edit for if it comes back
        if any(top_text_or_raw(part, m, p) is None for p in rows[k]['files']): del edits[k]
    return scan, rows, edits


def top_hidden(m, path):
    """True if the top layer hides this path (a checklist removal) and has no real file for it"""
    parts = rom_parts(path)
    d = find_dir(m, parts[:-1])
    return bool(d and find_file(d, parts[-1], True) and not find_file(d, parts[-1], False))


def top_text_or_raw(part, m, path):
    parts = rom_parts(path)
    d = find_dir(m, parts[:-1])
    f = d and find_file(d, parts[-1], False)
    return part.disk(store_of(d, f)) if f else None


def url_list(proj, part):
    scan, rows, edits = url_state(proj, part)
    order = [r[1] for r in components.URL_LABELS]
    out = []
    m = part.man()
    for k, r in rows.items():
        e = edits.get(k, {'mode': 'keep'})
        out.append(dict(r, mode=e['mode'], value=e.get('value') or r['url'], blank=components.BLANK_URL,
                        removed=all(top_hidden(m, p) for p in r['files']),
                        files=[{'path': p, 'in': scan[p]['part'], 'action': 'edit'} for p in r['files']]))
    out.sort(key=lambda x: (order.index(components.url_label(x['url'])[0])
                            if components.url_label(x['url'])[0] in order else 99, x['label'].lower()))
    return out


def apply_urls(proj, part, new_edits):
    """new_edits: {row key: {'mode': keep|custom|blank|delete, 'value': address for custom}}"""
    scan, rows, edits = url_state(proj, part)
    for k, v in new_edits.items():
        if isinstance(v, str): v = {'mode': 'custom', 'value': v}
        r = rows.get(k)
        if not r: raise HTTPError(400, 'unknown address: %s' % k)
        mode = v.get('mode') or 'keep'
        if mode not in r['modes']:
            raise HTTPError(400, '"%s" is not safe for %s. %s' % (mode, r['label'], r['why']))
        if mode == 'custom':
            val = (v.get('value') or '').strip()
            if not components.valid_url(val): raise HTTPError(400, 'not a valid web address: %s' % val)
            if val == r['url']: mode = 'keep'
            else: edits[k] = {'mode': 'custom', 'value': val}
        elif mode in ('blank', 'delete'):
            edits[k] = {'mode': mode}
        if mode == 'keep': edits.pop(k, None)
    m = part.man()
    orig_top = set(v['path'].lower() for v in part.orig_index().values() if not v.get('hidden'))
    n = 0
    for p, b in scan.items():
        parts = rom_parts(p)
        d = find_dir(m, parts[:-1])
        if d and find_file(d, parts[-1], True): continue          # hidden by a checklist choice
        g = components.url_group(p)[0]
        mine = {u: edits['%s#%s' % (u, g)] for u in set(b['urls']) if '%s#%s' % (u, g) in edits}
        cur = top_text_or_raw(part, m, p)
        if not mine:
            if cur and p.lower() not in orig_top: op_delete(part, m, parts, False); n += 1
            continue
        swap = {u: (e['value'] if e['mode'] == 'custom' else components.BLANK_URL)
                for u, e in mine.items() if e['mode'] != 'delete'}
        if b['kind'] == 'wgz':
            data = wgz_replace(b['raw'], swap)
        else:
            t = b['text']
            for u, e in mine.items():
                if e['mode'] == 'delete':
                    t2 = components.delete_url(t, u, g)
                    if t2 is None: raise HTTPError(400, 'could not find the entry for %s in %s' % (u, p))
                    t = t2
            data = encode_text(components.replace_urls(t, swap), b['encoding'], b['bom'], b['crlf'])
        if cur:
            with open(cur, 'rb') as fh:
                if fh.read() == data: continue
        def w(dst, data=data):
            with open(dst, 'wb') as fh: fh.write(data)
        op_put(part, m, parts, w); n += 1
    part.save_man(m)
    jsave(os.path.join(part.d, 'url_edits.json'), edits)
    return {'ok': True, 'msg': '%d file(s) updated' % n}


def lower_text(lower, path):
    """text of a file in the highest lower layer that has it"""
    for lp in sorted(lower, key=lambda p: -layer_no(p.id)):
        t = top_text(lp, lp.man(), path)
        if t is not None: return t
    return None


def top_text(part, m, path):
    parts = rom_parts(path)
    d = find_dir(m, parts[:-1])
    f = d and find_file(d, parts[-1], False)
    if not f: return None
    with open(part.disk(store_of(d, f)), 'rb') as fh: return decode_text(fh.read())


def api_components(h, q, name, pid):
    proj = Project(name)
    part = proj.part(pid)
    with LOCK:
        if not any(p.lower() == LANG_TXT.lower() for p in orig_index_paths(part)):
            n = layer_no(pid)
            if n is None or not any((layer_no(p['id']) or 9) < n for p in proj.meta['parts']):
                h.send_json({'supported': False}); return
            apps, lower, _ = app_state(proj, part)
            urls = url_list(proj, part)
            where = {}
            for lp in sorted(lower_parts_of(proj, part), key=lambda p: layer_no(p.id)):
                for p in orig_index_paths(lp): where[p.lower()] = (lp.id, p)   # higher layer wins

            def paths_of(a):
                out = [{'path': where.get(t.lower(), (None, t))[1], 'in': where.get(t.lower(), ('core',))[0], 'action': 'hide'}
                       for t in a['targets']]
                out += [{'path': where.get(sp.lower(), (None, sp))[1], 'in': where.get(sp.lower(), ('core',))[0],
                         'action': 'edit', 'line': ln} for sp, ln in a['edits']]
                mp = where.get(components.MENU_XML.lower(), (None, components.MENU_XML))
                out += [{'path': mp[1], 'in': mp[0] or 'core', 'action': 'edit', 'menu': True,
                         'line': 'menu entry 0x%08x' % u} for u in a.get('menu', [])]
                return out
            all_paths = [p for _, p in where.values()]
            top_paths = orig_index_paths(part)
            m = part.man()

            def read_any(path):
                t = top_text(part, m, path) or lower_text(lower_parts_of(proj, part), path)
                return t['text'] if t else None
            cfw = components.cfw_name(top_paths, all_paths + top_paths, read_any('/resource/versions/customersw.txt') or '')
            builtin = components.builtin_mods(all_paths + top_paths, read_any)
            kept, absent = components.other_apps(all_paths, [t for a in apps.values() for t in a['targets']])
            h.send_json({'supported': True, 'mode': 'apps', 'lower': lower, 'groups': components.APP_GROUPS, 'urls': urls,
                         'cfw': cfw, 'builtin': builtin, 'kept_apps': kept, 'absent_apps': absent,
                         'applist': applist_state(proj, part)[0],
                         'tcp': tcp_state(proj, part)[0],
                         'wlan': wlan_state(proj, part),
                         'mem': mem_state(proj, part),
                         'mms': mms_state(proj, part),
                         'tweaks': tweaks_state(proj, part),
                         'apps': [dict(key=k, name=a['name'], group=a['group'], note=a['note'], removed=a['removed'],
                                       files=len(a['targets']), kept_dlls=a['kept_dlls'], deleted=a.get('deleted', 0),
                                       script=bool(a['edits']), info=a.get('info') or components.APP_INFO.get(k, ''),
                                       app=a.get('app'), paths=paths_of(a))
                                  for k, a in apps.items()]})
            return
        det, sizes, present, (codes, default), _, _ = comp_state(part)
    if not det['languages']:
        h.send_json({'supported': False}); return

    def grp(files):
        return {'files': len(files), 'bytes': sum(sizes[p.lower()] for p in files),
                'present': sum(p.lower() in present for p in files)}
    langs = []
    for c, L in sorted(det['languages'].items()):
        g = grp(L['files'] + L['shared'])
        langs.append(dict(g, code=c, name=L['name'], listed=L['listed'], orig_default=L['default'],
                          enabled=(c in codes) if codes else g['present'] > 0))
    extras = [dict(grp(e['files']), key=k, label=e['label']) for k, e in det['extras'].items() if e['files']]
    h.send_json({'supported': True, 'mode': 'languages', 'languages': langs, 'extras': extras,
                 'default': default or det['default']})


def lower_files(lp):
    """lower-case paths currently present (not hidden) in a partition's workspace"""
    return set((d['path'] + f['name']).lower() for d in lp.man()['dirs'] for f in d['files'] if not f.get('hidden'))


def lower_deleted(lower):
    """paths that a lower ROFS had originally but no longer has (deleted for real)"""
    out = set()
    for lp in lower:
        now = lower_files(lp)
        out |= set(p.lower() for p in orig_index_paths(lp)) - now
    return out


def apply_apps(proj, part, remove, delete_apps=()):
    """Remove apps by hiding (hide entries in this top layer) or, for apps in delete_apps, by deleting their
    files from the lower ROFS partitions that hold them (ROFS1 is then rebuilt into the core on Build). Files
    that only exist in the core image are always hidden. Ticking an app again restores everything."""
    apps, _, scripts = app_state(proj, part)
    unknown = set(remove) - set(apps)
    if unknown: raise HTTPError(400, 'unknown app: %s' % ', '.join(sorted(unknown)))
    delete_apps = set(delete_apps) & set(remove)
    remove = set(remove) | set(k for k, a in apps.items() if a.get('app') and a['app'] in remove)
    m = part.man()
    want, dele = {}, {}
    for k, a in apps.items():                 # an app being kept wins over one being removed
        for t in a['targets']:
            want[t.lower()] = want.get(t.lower(), True) and (k in remove)
            if k in remove: dele[t.lower()] = dele.get(t.lower(), True) and (k in delete_apps)
    paths = {t.lower(): t for a in apps.values() for t in a['targets']}
    lower = lower_parts_of(proj, part)
    lman = {lp.id: lp.man() for lp in lower}
    lorig = {lp.id: set(p.lower() for p in orig_index_paths(lp)) for lp in lower}
    lnow = {lp.id: lower_files(lp) for lp in lower}
    dirty = set()
    n_hide = n_unhide = n_del = n_res = 0
    for low, rm in want.items():
        parts = rom_parts(paths[low])
        d = find_dir(m, parts[:-1])
        is_hidden = bool(d and find_file(d, parts[-1], True))
        holders = [lp for lp in lower if low in lorig[lp.id]]          # lower ROFS that ship this file
        if rm:
            present = [lp for lp in holders if low in lnow[lp.id]]
            if dele.get(low) and holders:
                for lp in present:
                    op_delete(lp, lman[lp.id], parts, False); dirty.add(lp.id); n_del += 1
                if is_hidden:                                          # nothing left to hide
                    while find_file(d, parts[-1], True): d['files'].remove(find_file(d, parts[-1], True))
            else:
                for lp in holders:                                     # was deleted, now hide instead
                    if low in lnow[lp.id]: continue
                    od, om = orig_files(lp)
                    dd, ff = orig_lookup(om)[low]
                    src = os.path.join(od, 'files', store_of(dd, ff))
                    op_put(lp, lman[lp.id], rom_parts(dd['path'] + ff['name']),
                           lambda dst, s=src: shutil.copyfile(s, dst))
                    dirty.add(lp.id); n_res += 1
                if not is_hidden:
                    op_hide(part, m, parts); n_hide += 1
        else:
            if is_hidden:
                while find_file(d, parts[-1], True): d['files'].remove(find_file(d, parts[-1], True))
                n_unhide += 1
            for lp in holders:
                if low in lnow[lp.id]: continue
                od, om = orig_files(lp)
                dd, ff = orig_lookup(om)[low]
                src = os.path.join(od, 'files', store_of(dd, ff))
                op_put(lp, lman[lp.id], rom_parts(dd['path'] + ff['name']), lambda dst, s=src: shutil.copyfile(s, dst))
                dirty.add(lp.id); n_res += 1
    for lp in lower:
        if lp.id in dirty: lp.save_man(lman[lp.id])
    # scripts: an edited copy in this layer overrides the lower layer's script
    n_scr = 0
    orig_top = set(v['path'].lower() for v in part.orig_index().values() if not v.get('hidden'))
    for sp, base in scripts.items():
        if base is None: continue
        rm = [ln for k, a in apps.items() if k in remove for p2, ln in a['edits'] if p2 == sp]
        cur = top_text(part, m, sp)
        if rm:
            txt = components.edit_script(base['text'], rm)
            data = encode_text(txt, base['encoding'], base['bom'], base['crlf'])
            if cur is None or cur['text'] != txt:
                def w(dst, data=data):
                    with open(dst, 'wb') as fh: fh.write(data)
                op_put(part, m, rom_parts(sp), w); n_scr += 1
        elif cur is not None and sp.lower() not in orig_top:
            op_delete(part, m, rom_parts(sp), False); n_scr += 1
    # menu layout: removed apps' entries taken out of an edited copy in this layer
    n_menu = 0
    menu = lower_text(lower, components.MENU_XML)
    if menu:
        uids = set(u for k, a in apps.items() if k in remove for u in a.get('menu', []))
        cur = top_text(part, m, components.MENU_XML)
        if uids:
            txt = components.menu_remove(menu['text'], uids)
            if cur is None or cur['text'] != txt:
                data = encode_text(txt, menu['encoding'], menu['bom'], menu['crlf'])
                op_put(part, m, rom_parts(components.MENU_XML), lambda dst, data=data: open(dst, 'wb').write(data))
                n_menu = len(uids)
        elif cur is not None and components.MENU_XML.lower() not in orig_top:
            op_delete(part, m, rom_parts(components.MENU_XML), False); n_menu = 1
    part.save_man(m)
    msg = []
    if n_menu: msg.append('menu layout updated')
    if n_del: msg.append('%d files deleted from %s' % (n_del, ', '.join(sorted(x.upper() for x in dirty))))
    if n_hide: msg.append('%d files hidden' % n_hide)
    if n_unhide or n_res: msg.append('%d brought back' % (n_unhide + n_res))
    if n_scr: msg.append('%d script(s) updated' % n_scr)
    return {'ok': True, 'msg': ', '.join(msg) or 'nothing to change'}


def applist_state(proj, part):
    lower = lower_parts_of(proj, part)
    base = lower_text(lower, components.APPLIST_SCRIPT)
    cur = top_text(part, part.man(), components.APPLIST_SCRIPT)
    mk = components.applist_marker(cur['text']) if cur else None
    return {'supported': bool(base and components.has_line(base['text'], 'cmd z:\\Private\\101F80BE\\sc\\install')),
            'on': bool(mk), 'marker': mk}, base, cur


def removed_widget_dirs(proj, part, m):
    """C: install folders of the ROM widgets this layer hides (deleted by the one-time block)"""
    lower = lower_parts_of(proj, part)
    out = []
    for d in m['dirs']:
        if not d['path'].lower().startswith(components.WIDGET_DIR): continue
        for f in d['files']:
            if f.get('hidden') and f['name'].lower() == 'manifest.dat':
                t = lower_text(lower, d['path'] + f['name'])
                c = t and components.widget_c_dir(t['text'])
                if c and c not in out: out.append(c)
    return sorted(out)


def applist_apply(proj, part, mode):
    """mode: True (on, keep the marker), 'again' (on with a new marker: runs once more), False (off)"""
    st, base, cur = applist_state(proj, part)
    m = part.man()
    orig_top = set(v['path'].lower() for v in part.orig_index().values() if not v.get('hidden'))
    sp = components.APPLIST_SCRIPT
    mk = None
    if mode:
        if not st['supported']: raise HTTPError(400, 'this firmware has no Reborn boot scripts to run it from')
        mk = st['marker'] if st['marker'] and mode != 'again' else 'applistreset_' + time.strftime('%Y%m%d%H%M%S')
        txt = components.applist_add(base['text'], mk, removed_widget_dirs(proj, part, m))
        if cur is None or cur['text'] != txt:
            data = encode_text(txt, base['encoding'], base['bom'], base['crlf'])
            op_put(part, m, rom_parts(sp), lambda dst, data=data: open(dst, 'wb').write(data))
        mp = components.APPLIST_MARKER_DIR + mk
        if top_text_or_raw(part, m, mp) is None:
            op_put(part, m, rom_parts(mp), lambda dst: open(dst, 'wb').write(b'app list rebuilt once'))
    elif cur is not None and sp.lower() not in orig_top:
        op_delete(part, m, rom_parts(sp), False)
    d = find_dir(m, rom_parts(components.APPLIST_MARKER_DIR))
    for f in list(d['files']) if d else []:       # markers of earlier runs
        if f['name'].lower().startswith('applistreset') and f['name'] != mk and not f.get('hidden'):
            op_delete(part, m, rom_parts(components.APPLIST_MARKER_DIR + f['name']), False)
    part.save_man(m)
    return 'app-list refresh ' + ('on (' + mk + ')' if mk else 'off')


def tcp_state(proj, part):
    """network tuning: which TCP_TUNE values this layer's edited tcpip.ini sets"""
    base = lower_text(lower_parts_of(proj, part), components.TCPIP_INI)
    cur = top_text(part, part.man(), components.TCPIP_INI)
    if not base: return {'supported': False}, base, cur
    bv, cv = components.tcp_values(base['text']), components.tcp_values((cur or base)['text'])
    st = {'supported': True, 'stock': {}, 'on': {}}
    for k, (ini, val, label) in components.TCP_TUNE.items():
        st['stock'][k] = bv.get(ini)
        st['on'][k] = cv.get(ini) == val and bv.get(ini) != val
    st['options'] = [dict(key=k, ini=ini, value=val, label=label, stock=bv.get(ini)) for k, (ini, val, label) in components.TCP_TUNE.items()]
    return st, base, cur


def tcp_apply(proj, part, want):
    """want: {key: bool}; writes an edited tcpip.ini into this layer, or removes it when nothing is tuned"""
    st, base, cur = tcp_state(proj, part)
    if not st['supported']: raise HTTPError(400, 'no tcpip.ini in the lower layers')
    m = part.man()
    orig_top = set(v['path'].lower() for v in part.orig_index().values() if not v.get('hidden'))
    bv = components.tcp_values(base['text'])
    vals = {}
    for k, (ini, val, label) in components.TCP_TUNE.items():
        on = want.get(k, st['on'][k])
        if on: vals[ini] = val
        elif ini in bv: vals[ini] = bv[ini]
    txt = components.tcp_set(base['text'], vals)
    if txt == base['text'] or txt == base['text'].replace('\r\n', '\n'):
        if cur is not None and components.TCPIP_INI.lower() not in orig_top:
            op_delete(part, m, rom_parts(components.TCPIP_INI), False)
    elif cur is None or cur['text'] != txt:
        data = encode_text(txt, base['encoding'], base['bom'], True)   # the file must keep CR-LF line ends
        op_put(part, m, rom_parts(components.TCPIP_INI), lambda dst, data=data: open(dst, 'wb').write(data))
    part.save_man(m)
    on = [k for k in components.TCP_TUNE if vals.get(components.TCP_TUNE[k][0]) == components.TCP_TUNE[k][1] and bv.get(components.TCP_TUNE[k][0]) != components.TCP_TUNE[k][1]]
    return 'network tuning: ' + (', '.join('%s %d KB' % ('upload' if k == 'send' else 'download', components.TCP_TUNE[k][1] // 1024) for k in on) or 'stock')


def wlan_state(proj, part):
    """newer Wi-Fi driver copy in this layer: on/off, and the space it would need"""
    asset = os.path.join(HERE, 'assets', components.WLAN_ASSET)
    if not os.path.exists(asset) or 'wlanpdd.pdd' not in core_set(proj) or layer_no(part.id) is None:
        return {'supported': False}
    m = part.man()
    disk = top_text_or_raw(part, m, components.WLAN_PDD)
    on = False
    if disk:
        with open(disk, 'rb') as fh: on = hashlib.md5(fh.read()).hexdigest() == components.WLAN_MD5
    sp = space_info(part, packed_size(part, [] if on else [(components.WLAN_PDD, asset)]))
    return {'supported': True, 'on': on, 'other': bool(disk) and not on, 'size': os.path.getsize(asset),
            'info': components.WLAN_INFO, 'space': sp, 'grow_to': GROW_LIMIT.get(part.id)}


def wlan_apply(proj, part, on):
    st = wlan_state(proj, part)
    if not st['supported']: raise HTTPError(400, 'this firmware has no wlanpdd.pdd to replace')
    if st['other']: raise HTTPError(400, '%s already has a different %s' % (part.id.upper(), components.WLAN_PDD))
    m = part.man()
    if on and not st['on']:
        if st['space']['status'] == 'too_big':
            raise HTTPError(400, 'does not fit: %d bytes, the partition holds at most %d' % (st['space']['size'], st['space']['grow_max']))
        asset = os.path.join(HERE, 'assets', components.WLAN_ASSET)
        op_put(part, m, rom_parts(components.WLAN_PDD), lambda dst: shutil.copyfile(asset, dst))
    elif not on and st['on']:
        op_delete(part, m, rom_parts(components.WLAN_PDD), False)
    else:
        return ''
    part.save_man(m)
    msg = 'Wi-Fi driver ' + ('6.1.1.116 added' if on else 'removed (back to the firmware\'s)')
    if on and st['space']['status'] == 'grow':
        msg += '. %s now needs %d more 256 KB block(s): set "grow to" 0x%08x under Build (untested on a phone)' % (
            part.id.upper(), st['space']['blocks_needed'], GROW_LIMIT.get(part.id, 0))
    return msg


def mem_state(proj, part):
    lower = lower_parts_of(proj, part)
    m = part.man()
    out = {}
    for k, (path, asset, md5, label, info) in components.MEM_OPTS.items():
        a = os.path.join(HERE, 'assets', asset)
        if not os.path.exists(a) or lower_text(lower, path) is None: continue
        disk = top_text_or_raw(part, m, path)
        on = False
        if disk:
            with open(disk, 'rb') as fh: on = hashlib.md5(fh.read()).hexdigest() == md5
        out[k] = {'on': on, 'other': bool(disk) and not on, 'label': label, 'info': info, 'size': os.path.getsize(a)}
    return out


def mem_apply(proj, part, want):
    st = mem_state(proj, part)
    m = part.man()
    done = []
    for k, on in want.items():
        if k not in st or bool(on) == st[k]['on']: continue
        path, asset = components.MEM_OPTS[k][:2]
        if st[k]['other']: raise HTTPError(400, '%s already has a different %s' % (part.id.upper(), path))
        if on:
            a = os.path.join(HERE, 'assets', asset)
            op_put(part, m, rom_parts(path), lambda dst, a=a: shutil.copyfile(a, dst))
        else:
            op_delete(part, m, rom_parts(path), False)
        done.append('%s %s' % ('graphics memory' if k == 'goom' else 'RAM', 'Delight' if on else 'firmware'))
    part.save_man(m)
    return ('memory settings: ' + ', '.join(done)) if done else ''


def lower_raw(lower, path):
    """bytes of a file in the highest lower layer that has it"""
    for lp in sorted(lower, key=lambda p: -layer_no(p.id)):
        disk = top_text_or_raw(lp, lp.man(), path)
        if disk:
            with open(disk, 'rb') as fh: return fh.read()
    return None


def mms_state(proj, part):
    """MMS off: {'reject': {...}, 'feature': {...}} for the levers this firmware has, {} when none"""
    lower = lower_parts_of(proj, part)
    m = part.man()
    orig_top = set(v['path'].lower() for v in part.orig_index().values() if not v.get('hidden'))
    out = {}
    base = lower_text(lower, components.MMS_CENREP)
    if base and len(components.mms_cenrep_values(base['text'])) == len(components.MMS_RECV_KEYS):
        cur = top_text(part, m, components.MMS_CENREP)
        vals = components.mms_cenrep_values((cur or base)['text'])
        stock = components.mms_cenrep_values(base['text'])
        out['reject'] = {'on': all(v == components.MMS_REJECT for v in vals.values()),
                         'other': components.MMS_CENREP.lower() in orig_top,
                         'stock': {components.MMS_RECV_KEYS[k]: v for k, v in stock.items()},
                         'label': 'Refuse incoming MMS (retrieval Off at home and abroad)',
                         'info': components.MMS_INFO['reject']}
    raw = lower_raw(lower, components.FEATURES_DAT)
    try: stock_on = raw is not None and components.feature_on(raw, components.KFEATURE_MMS)
    except ValueError: stock_on = None
    if stock_on is not None:
        disk = top_text_or_raw(part, m, components.FEATURES_DAT)
        on = False
        if disk:
            with open(disk, 'rb') as fh:
                try: on = components.feature_on(fh.read(), components.KFEATURE_MMS) is False
                except ValueError: on = False
        if on: out['feature'] = {'on': on, 'other': components.FEATURES_DAT.lower() in orig_top,
                          'stock': bool(stock_on), 'label': 'Switch the MMS feature off (no MMS in Messaging and Send menus)',
                          'info': components.MMS_INFO['feature']}
    return out


def mms_apply(proj, part, want):
    """want: {'reject': bool, 'feature': bool}; writes or removes the edited copies in this layer"""
    st = mms_state(proj, part)
    lower = lower_parts_of(proj, part)
    m = part.man()
    done = []
    for k, on in want.items():
        if k not in st or bool(on) == st[k]['on']: continue
        path = components.MMS_CENREP if k == 'reject' else components.FEATURES_DAT
        if st[k]['other']: raise HTTPError(400, '%s already has its own %s' % (part.id.upper(), path))
        if not on:
            op_delete(part, m, rom_parts(path), False)
        elif k == 'reject':
            base = lower_text(lower, path)
            txt = components.mms_cenrep_set(base['text'], {key: components.MMS_REJECT for key in components.MMS_RECV_KEYS})
            if txt is None: raise HTTPError(400, 'MMS settings file lacks the receiving-mode keys')
            data = encode_text(txt, base['encoding'], base['bom'], base['crlf'])
            op_put(part, m, rom_parts(path), lambda dst, data=data: open(dst, 'wb').write(data))
        else:
            raise HTTPError(409, 'A features.dat copy in this layer kept the phone from booting; use "Hide MMS from the menus" (ROFS1) instead')
            try: data = components.features_build(lower_raw(lower, path), {components.KFEATURE_MMS: False})
            except ValueError as e: raise HTTPError(400, 'features.dat: %s' % e)
            op_put(part, m, rom_parts(path), lambda dst, data=data: open(dst, 'wb').write(data))
        done.append(('MMS retrieval ' + ('off' if on else 'firmware default')) if k == 'reject'
                    else ('MMS feature ' + ('off' if on else 'on (firmware)')))
    part.save_man(m)
    return ', '.join(done)


def tweak_sources(proj, part):
    """(m, orig_top, effects): effects = {file name: (path, firmware bytes)} from the lower layers"""
    lower = lower_parts_of(proj, part)
    orig_top = set(v['path'].lower() for v in part.orig_index().values() if not v.get('hidden'))
    fx = {}
    for lp in sorted(lower, key=lambda p: layer_no(p.id)):           # highest layer last, so it wins
        lm = lp.man()
        d = find_dir(lm, rom_parts(tweaks.FX_DIR))
        for f in (d['files'] if d else []):
            path = d['path'] + f['name']
            if f.get('hidden') or not tweaks.fx_owner(f['name']) or path.lower() in orig_top: continue
            with open(lp.disk(store_of(d, f)), 'rb') as fh: raw = fh.read()
            if tweaks.fx_has(raw): fx[f['name'].lower()] = (path, raw)
    return part.man(), orig_top, fx


def top_bytes(part, m, path):
    disk = top_text_or_raw(part, m, path)
    if not disk: return None
    with open(disk, 'rb') as fh: return fh.read()


def tweaks_state(proj, part):
    """{'groups': [...], 'items': [...]}: firmware value and the value saved in this layer; None when there are none"""
    lower = lower_parts_of(proj, part)
    m, orig_top, fx = tweak_sources(proj, part)
    fxv = {}
    for name, (path, raw) in fx.items():
        fxv.setdefault(tweaks.fx_owner(name), []).append(tweaks.fx_percent(raw, top_bytes(part, m, path)))
    texts, items = {}, []
    for t in tweaks.TWEAKS:
        if t['kind'] == 'fx':
            vals = fxv.get(t['id'])
            if not vals: continue
            stock, value, files = 100, vals[0] if len(set(vals)) == 1 else None, len(vals)
        else:
            path = tweaks.cenrep_path(t)
            if path in orig_top: continue                           # this layer came with its own copy
            if path not in texts: texts[path] = (lower_text(lower, path), top_text(part, m, path))
            base, cur = texts[path]
            stock = tweaks.get(base['text'], t) if base else None
            if stock is None: continue
            value, files = tweaks.get(cur['text'], t) if cur else stock, 1
        items.append(dict({k: t[k] for k in ('id', 'group', 'label', 'unit', 'info', 'trade', 'lo', 'hi', 'safe', 'max')},
                          names=t.get('names') or ['Safe', 'Max'], risky=t.get('risky'), fresh=bool(t.get('fresh')),
                          whole=t['scale'] == 1, stock=stock, value=value, files=files,
                          path=tweaks.FX_DIR + '*.fxml' if t['kind'] == 'fx' else path))
    pops = popups_state(proj, part, lower, m, orig_top)
    if not items and not pops: return None
    have = set(i['group'] for i in items)
    return {'groups': [dict(key=k, label=l, info=i) for k, l, i in tweaks.GROUPS if k in have], 'items': items, 'popups': pops,
            'space': space_info(part, packed_size(part, []))}


def popups_state(proj, part, lower, m, orig_top):
    """pop-ups that can be turned off: firmware settings (saved in this layer) and patches of ROFS1 sysap.exe"""
    out = []
    for p in tweaks.POPUPS:
        path = tweaks.cenrep_path(p)
        base = None if path in orig_top else lower_text(lower, path)
        if not base or tweaks.popup_hidden(base['text'], p) is not False: continue      # absent, or already off in this firmware
        cur = top_text(part, m, path)
        out.append(dict(id=p['id'], label=p['label'], info=p['info'], trade=p['trade'], path=path, via=part.id, error=None,
                        hidden=bool(tweaks.popup_hidden((cur or base)['text'], p))))
    sy = restart_state(proj)
    if sy:
        for k, (label, info, trade, _) in sysaprestart.NOTES.items():
            out.append(dict(id=k, label=label, info=info, trade=trade, path=sysaprestart.PATH, via='rofs1', error=sy['error'],
                            hidden=k in sy['notes']))
    bins = popup_bins_state(proj)
    for p in tweaks.POPUP_BINS:
        if p['id'] in bins:
            out.append(dict(id=p['id'], label=p['label'], info=p['info'], trade=p['trade'], path=p['path'], via='rofs1', **bins[p['id']]))
    return out


def popups_apply(proj, part, want):
    """want: {pop-up id: True = hide}"""
    lower = lower_parts_of(proj, part)
    m, orig_top, _ = tweak_sources(proj, part)
    st = {p['id']: p for p in popups_state(proj, part, lower, m, orig_top)}
    for k, v in want.items():
        if k not in st: raise HTTPError(400, 'unknown pop-up %r' % k)
        if type(v) is not bool: raise HTTPError(400, 'pop-ups must be true or false')
    todo = {k: v for k, v in want.items() if v != st[k]['hidden']}
    if not todo: return ''
    notes = {k for k in sysaprestart.NOTES if (todo[k] if k in todo else k in st and st[k]['hidden'])}
    if any(k in sysaprestart.NOTES for k in todo): sysap_apply(proj, notes=notes)         # can fail, so before the rest
    for p in tweaks.POPUP_BINS:
        if p['id'] in todo: popup_bin_apply(proj, p, todo[p['id']])
    for p in tweaks.POPUPS:
        if p['id'] not in todo: continue
        path = tweaks.cenrep_path(p)
        base = lower_text(lower, path); cur = top_text(part, m, path) or base
        try: txt = tweaks.popup_put(cur['text'], p, base['text'], todo[p['id']])
        except ValueError as e: raise HTTPError(400, str(e))
        data = encode_text(txt, cur['encoding'], cur['bom'], cur['crlf'])
        if data != lower_raw(lower, path): op_put(part, m, rom_parts(path), lambda dst, data=data: Path(dst).write_bytes(data))
        elif top_text_or_raw(part, m, path): op_delete(part, m, rom_parts(path), False)
        part.save_man(m)
    return '%d pop-up(s) saved' % len(todo)


def tweaks_apply(proj, part, want):
    """want: {tweak id: value}. Edits copies in this layer; a copy equal to the firmware's file is removed again"""
    st = tweaks_state(proj, part)
    items = {i['id']: i for i in (st or {}).get('items', [])}
    todo = {}
    for k, v in want.items():
        if k not in items: raise HTTPError(400, 'unknown setting %r' % k)
        # back to the firmware's value is always allowed, even outside the range
        if v == items[k]['stock'] and not isinstance(v, bool): todo[k] = items[k]['stock']
        else:
            try: todo[k] = tweaks.check(tweaks.BY_ID[k], v)
            except ValueError as e: raise HTTPError(400, str(e))
    todo = {k: v for k, v in todo.items() if v != items[k]['value']}
    if not todo: return ''
    lower = lower_parts_of(proj, part)
    m, orig_top, fx = tweak_sources(proj, part)
    out = []                                                        # (path, new bytes or None = remove), computed before writing
    for name, (path, raw) in fx.items():
        k = tweaks.fx_owner(name)
        if k in todo:
            new = tweaks.fx_scale(raw, todo[k])
            out.append((path, None if new == raw else new))
    files = {}
    for k, v in todo.items():
        t = tweaks.BY_ID[k]
        if t['kind'] != 'fx': files.setdefault(tweaks.cenrep_path(t), []).append((t, v))
    for path, sets in files.items():
        base = lower_text(lower, path)
        cur = top_text(part, m, path) or base
        txt = cur['text']
        try:
            for t, v in sets: txt = tweaks.put(txt, t, v)
        except ValueError as e: raise HTTPError(400, str(e))
        data = encode_text(txt, cur['encoding'], cur['bom'], cur['crlf'])
        out.append((path, None if data == lower_raw(lower, path) else data))
    for path, data in out:
        if data is not None: op_put(part, m, rom_parts(path), lambda dst, data=data: Path(dst).write_bytes(data))
        elif top_text_or_raw(part, m, path): op_delete(part, m, rom_parts(path), False)
    fxd = find_dir(m, rom_parts(tweaks.FX_DIR))
    if fxd and not fxd['files'] and not fxd['subdirs'] and not any(x.startswith(tweaks.FX_DIR) for x in orig_top):
        op_rmdir(part, m, rom_parts(tweaks.FX_DIR))                  # no empty folder left behind
    part.save_man(m)
    sp = space_info(part, packed_size(part, []))
    return '%d phone setting(s) saved' % len(todo) + ('' if sp['status'] == 'fits' else
        ', but %s is now %d KB too full to build: put an animation group back to Current' % (part.id.upper(), (sp['size'] - sp['capacity'] + 1023) // 1024))


def api_components_apply(h, q, name, pid):
    proj = Project(name)
    part = proj.part(pid)
    b = h.body_json()
    if 'url_edits' in b:
        with LOCK:
            res = apply_urls(proj, part, dict(b.get('url_edits') or {}))
        h.send_json(res); return
    if 'tweaks' in b or 'popups' in b:
        tw, pop = b.get('tweaks') or {}, b.get('popups') or {}
        if not isinstance(tw, dict): raise HTTPError(400, 'tweaks must be an object')
        if not isinstance(pop, dict): raise HTTPError(400, 'popups must be an object')
        with LOCK:
            msg = ', '.join(x for x in (tweaks_apply(proj, part, tw) if tw else '', popups_apply(proj, part, pop) if pop else '') if x)
        h.send_json({'ok': True, 'msg': msg or 'nothing to change'}); return
    if 'tcp_tune' in b or 'wlan_driver' in b or 'mem_opts' in b or 'mms' in b:
        with LOCK:
            msg = []
            if 'mms' in b:
                msg.append(mms_apply(proj, part, {k: bool(v) for k, v in (b.get('mms') or {}).items() if k in ('reject', 'feature')}))
            if 'tcp_tune' in b:
                msg.append(tcp_apply(proj, part, {k: bool(v) for k, v in (b.get('tcp_tune') or {}).items() if k in components.TCP_TUNE}))
            if 'wlan_driver' in b:
                msg.append(wlan_apply(proj, part, bool(b['wlan_driver'])))
            if 'mem_opts' in b:
                msg.append(mem_apply(proj, part, dict(b.get('mem_opts') or {})))
        h.send_json({'ok': True, 'msg': ', '.join(x for x in msg if x) or 'nothing to change'}); return
    if 'remove_apps' in b or 'applist_reset' in b:
        with LOCK:
            res = {'ok': True, 'msg': ''}
            if 'remove_apps' in b:
                rm = set(b.get('remove_apps') or [])
                res = apply_apps(proj, part, rm, rm if b.get('really_delete') else set(b.get('delete_apps') or []))
            if 'remove_apps' in b and 'applist_reset' not in b and applist_state(proj, part)[0]['on']:
                applist_apply(proj, part, True)           # keep the widget list in the block up to date
            if 'applist_reset' in b:
                mode = b['applist_reset']
                if mode not in (True, False, 'again'): raise HTTPError(400, 'applist_reset must be true, false or "again"')
                st = applist_state(proj, part)[0]
                if mode == 'again' or bool(mode) != st['on']:
                    note = applist_apply(proj, part, mode)
                    res['msg'] = ', '.join(x for x in (res['msg'] if res['msg'] != 'nothing to change' else '', note) if x) or 'nothing to change'
        h.send_json(res); return
    keep = set(int(c) for c in b.get('keep') or [])
    drop = [k for k in b.get('drop_extras') or [] if k in components.EXTRAS]
    default = int(b.get('default') or 0)
    if not keep: raise HTTPError(400, 'keep at least one language')
    if default not in keep: raise HTTPError(400, 'the default language must be one you keep')
    with LOCK:
        det, sizes, present, (codes, _), ol, od = comp_state(part)
        if not keep <= set(det['languages']): raise HTTPError(400, 'unknown language code')
        remove = set(p.lower() for p in components.plan(det, keep, drop))
        group_files = set(p.lower() for L in det['languages'].values() for p in L['files'] + L['shared'])
        group_files |= set(p.lower() for e in det['extras'].values() for p in e['files'])
        m = part.man()
        n_del = n_res = 0
        for k in sorted(group_files):
            if k in remove and k in present:
                op_delete(part, m, rom_parts(k), False); n_del += 1
            elif k not in remove and k not in present:
                d, f = ol[k]
                src = os.path.join(od, 'files', store_of(d, f))
                op_put(part, m, rom_parts(d['path'] + f['name']), lambda dst, s=src: shutil.copyfile(s, dst))
                n_res += 1
        # languages.txt: original order, kept codes only, chosen default
        lt = ol.get(LANG_TXT.lower())
        if lt:
            with open(os.path.join(od, 'files', store_of(*lt)), 'rb') as fh: t = decode_text(fh.read())
            orig_codes, _ = components.read_languages(t['text'])
            new_codes = [c for c in orig_codes if c in keep] + sorted(keep - set(orig_codes))
            txt = ''.join('%02d%s\n' % (c, ',d' if c == default else '') for c in new_codes)
            data = encode_text(txt, t['encoding'], t['bom'], t['crlf'])

            def w(dst):
                with open(dst, 'wb') as fh: fh.write(data)
            op_put(part, m, rom_parts(LANG_TXT), w)
        part.save_man(m)
    h.send_json({'ok': True, 'deleted': n_del, 'restored': n_res,
                 'msg': '%d files removed, %d restored' % (n_del, n_res)})


def api_build(h, q, name):
    proj = Project(name)
    b = h.body_json()
    stamp = b.get('stamp') or None
    if stamp is not None and not (isinstance(stamp, str) and VERSION_DATE.fullmatch(stamp)): raise HTTPError(400, 'stamp must look like 2026-01-31 18:30')
    title = b.get('title') or None
    if title is not None and not (isinstance(title, str) and VERSION_TITLE.fullmatch(title)):
        raise HTTPError(400, 'Firmware name: up to 40 plain letters, digits, spaces and . , - _ ( ) + \' & ! #')
    with LOCK:
        if title: proj.meta['version_title'] = title            # saved with the build result
        ls = lock_state(proj)
        compiled = False
        if ls and ls['on'] and (ls.get('stale') and ls.get('auto') or ls.get('current') is False):
            compiled = bool(lock_apply(proj, True))      # latest secuistyle.dll, compiled if its source changed
        res = build_project(proj, b.get('grow') or {}, stamp, title)
    if res.get('lockscreen'): res['lockscreen']['compiled'] = compiled
    h.send_json(res)


def build_outputs(proj):
    """the last build's individual files (rebuilt .fpsx + patched .vpl) with checksums and their folder in the zip"""
    lb = proj.meta.get('last_build')
    if not lb: return []
    names = list(lb.get('files', []))
    vpl = proj.meta.get('vpl')
    if vpl and lb.get('vpl', {}).get('patched'): names.append(os.path.basename(vpl))
    folder = {os.path.basename(e['rel']).lower(): os.path.dirname(e['name']) for e in proj.meta.get('entries', []) if not e.get('dir')}
    out = []
    for n in names:
        fp = os.path.join(proj.out, os.path.basename(n))
        if not os.path.isfile(fp) or n == lb['output']['name']: continue
        st = os.stat(fp)
        out.append({'name': n, 'size': st.st_size, 'md5': md5_of(fp, st), 'crc': '%08x' % crc32_file(fp),
                    'kind': 'vpl' if n.lower().endswith('.vpl') else 'fpsx', 'folder': folder.get(n.lower(), '')})
    return out


BEST_SLOT = [('core', 'MCU'), ('rofs2', 'PPM1'), ('rofs3', 'PPM2'), ('uda', 'CNT1')]


def after_flash(proj, files):
    """what to do on the phone after flashing this build (BEST slots, menu reset, one-time app-list refresh)"""
    names = [f['name'].lower() for f in files if f['kind'] == 'fpsx']
    slots = [slot for key, slot in BEST_SLOT if any(key in n for n in names)]
    out = {'slots': slots, 'menu': False, 'widgets': False, 'applist': None}
    top = next((p for p in proj.meta['parts'] if p['id'] == 'rofs3'), None)
    if not top: return out
    part = proj.part('rofs3')
    m = part.man()
    out['menu'] = top_text(part, m, components.MENU_XML) is not None
    out['widgets'] = any(path.lower().startswith(components.WIDGET_DIR) and any(f.get('hidden') for f in d.get('files', []))
                         for path, d in dir_index(m).items())
    st = applist_state(proj, part)[0]
    if st['on']: out['applist'] = st['marker']
    return out


def api_outputs(h, q, name):
    proj = Project(name)
    with LOCK:
        files = build_outputs(proj)
        h.send_json({'files': files, 'after': after_flash(proj, files) if files else None})


def api_download(h, q, name):
    proj = Project(name)
    lb = proj.meta.get('last_build')
    if not lb: raise HTTPError(404, 'build first')
    if q.get('files') is not None:                    # several files, zipped in their original folder layout
        want = [x for x in q.get('files').split(',') if x]
        with LOCK: outs = {o['name']: o for o in build_outputs(proj)}
        bad = [x for x in want if x not in outs]
        if not want or bad: raise HTTPError(404, 'no such output file: %s' % ', '.join(bad))
        tmp = os.path.join(proj.out, '.selected.zip')
        with zipfile.ZipFile(tmp, 'w', zipfile.ZIP_DEFLATED, compresslevel=6) as z:
            for n in want:
                z.write(os.path.join(proj.out, n), '/'.join(x for x in (outs[n]['folder'], n) if x))
        stem = os.path.splitext(lb['output']['name'])[0]
        h.send_file(tmp, '%s-files-%s.zip' % (stem, lb['time'].replace(' ', '_').replace(':', '')), 'application/zip')
        return
    fn = q.get('file') or lb['output']['name']
    allowed = {lb['output']['name']} | set(lb.get('files', [])) | set(o['name'] for o in build_outputs(proj))
    if fn not in allowed: raise HTTPError(404, 'no such output file')
    fp = os.path.join(proj.out, os.path.basename(fn))
    if not os.path.isfile(fp): raise HTTPError(404, 'build first')
    h.send_file(fp, fn)


P = r'([A-Za-z0-9][A-Za-z0-9._-]{0,63})'
PART = r'([a-z0-9-]{1,40})'
# ------------------------------------------------------------------ import apps from another firmware
GROW_LIMIT = {'rofs3': 0x0bc80000}    # end of the ROFS3 partition on RM-626 (REPORT.md §8)


def core_set(proj):
    info = next((p for p in proj.meta['parts'] if 'core' in os.path.basename(p['fpsx']).lower()), None)
    if not info: return frozenset()
    fp = under(proj.src, info['fpsx'])
    st = os.stat(fp)
    cp = os.path.join(proj.d, 'core_names.json')
    key = [st.st_size, st.st_mtime_ns]
    if os.path.exists(cp):
        c = jload(cp)
        if c.get('key') == key: return frozenset(c['names'])
    with open(fp, 'rb') as fh: names = importer.core_names(fh.read())
    jsave(cp, {'key': key, 'names': sorted(names)})
    return frozenset(names)


def top_part(proj):
    rofs = [p for p in proj.meta['parts'] if layer_no(p['id']) is not None]
    return Part(proj, max(rofs, key=lambda p: layer_no(p['id']))) if rofs else None


def project_view(proj):
    files, masked = {}, set()
    for info in sorted(proj.meta['parts'], key=lambda p: -(layer_no(p['id']) or 0)):
        if layer_no(info['id']) is None: continue
        part = Part(proj, info)
        seen = {}
        for d in part.man()['dirs']:
            for f in d['files']:
                rp = d['path'] + f['name']; low = rp.lower()
                if low in files or low in masked: continue
                if f.get('hidden'): seen.setdefault(low, None)
                else: seen[low] = (rp, part.disk(store_of(d, f)), part.id)
        for low, v in seen.items():
            if v is None: masked.add(low)
            else: files[low] = v
    label = proj.name
    top = top_part(proj)
    if top:
        cs = files.get('/resource/versions/customersw.txt')
        txt = ''
        if cs:
            with open(cs[1], 'rb') as fh: t = decode_text(fh.read())
            txt = t['text'] if t else ''
        label = components.cfw_name(orig_index_paths(top), [v[0] for v in files.values()], txt) or proj.name
    return importer.View(label, files, core_set(proj))


def part_layout(part):
    cp = os.path.join(part.d, 'layout.json')
    st = os.stat(part.orig)
    if os.path.exists(cp):
        c = jload(cp)
        if c.get('key') == [st.st_size, st.st_mtime_ns]: return c
    raw, _, _, lay = fpsx_layout(part.orig)
    del raw
    c = {'key': [st.st_size, st.st_mtime_ns], 'capacity': lay['capacity'], 'data_end': lay['data_end']}
    jsave(cp, c)
    return c


def packed_size(part, extra):
    """exact ROFS image size after adding extra [(rom path, source disk path)] (dry run on a hard-linked copy)"""
    with tempfile.TemporaryDirectory(dir=part.d) as t:
        r = os.path.join(t, 'rofs')
        shutil.copytree(part.rofs, r, copy_function=os.link)
        fdir = os.path.join(r, 'files')

        class TP:
            def disk(self, rel): return under(fdir, rel)
        m = jload(os.path.join(r, 'manifest.json'))

        def w(dst, s):
            if os.path.exists(dst): os.unlink(dst)            # never write through a hard link
            shutil.copyfile(s, dst)
        for path, disk in extra:
            op_put(TP(), m, rom_parts(path), lambda dst, s=disk: w(dst, s))
        jsave(os.path.join(r, 'manifest.json'), m)
        with contextlib.redirect_stdout(io.StringIO()):
            rofstool.pack(r, os.path.join(t, 'img'))
        return os.path.getsize(os.path.join(t, 'img'))


def space_info(part, size):
    lay = part_layout(part)
    cap = lay['capacity']
    lim = GROW_LIMIT.get(part.id)
    grow_max = cap + max(0, (lim - lay['data_end']) // 0x40000 * 0x40000) if lim and lay['data_end'] <= lim else cap
    return {'size': size, 'capacity': cap, 'grow_max': grow_max,
            'status': 'fits' if size <= cap else 'grow' if size <= grow_max else 'too_big',
            'blocks_needed': max(0, -(-(size - cap) // 0x40000)) if size > cap else 0}


# ------------------------------------------------------------------ preinstalled .sis packages
# The packages stay in <project>/preinstall/ and never touch the workspace: each build adds them, and the start-up
# script lines that install them, to a throw-away copy of the partition tree.
PRE_MAX = 64 << 20
PRE_SPARE = 2048                       # kept free per partition: folder entries of the packages and markers


def pre_dir(proj): return os.path.join(proj.d, 'preinstall')


def pre_data(proj):
    p = os.path.join(pre_dir(proj), 'packages.json')
    return jload(p) if os.path.exists(p) else {}


def pre_items(proj): return pre_data(proj).get('items', [])


def pre_swaps(proj): return pre_data(proj).get('swaps', [])


def pre_save(proj, items=None, swaps=None):
    d = {'items': pre_items(proj) if items is None else items, 'swaps': pre_swaps(proj) if swaps is None else swaps}
    os.makedirs(pre_dir(proj), exist_ok=True)
    jsave(os.path.join(pre_dir(proj), 'packages.json'), d)


def pre_asset(s): return os.path.join(HERE, 'assets', s['asset'])


def swap_state(proj, top, big):
    """the newer system files this firmware can take: [{swap, on, delta bytes, error}]"""
    out, on = [], pre_swaps(proj)
    tm, bm = top.man(), big.man() if big else None
    for s in preinstall.SWAPS if big else ():
        f = locate_or_none(bm, s['path']); err = None
        have = md5_file(big.disk(top_store(bm, s['path']))) if f else None
        if s['stock'] is None and not f and os.path.basename(s['path']) not in core_set(proj): continue
        if s['stock'] and not f: continue
        if have == s['md5']: err = 'Your ROFS1 already has this file.'
        elif have != s['stock']: err = 'ROFS1 has a different version of this file, so it is left alone.'
        elif locate_or_none(tm, s['path']) or top_hidden(tm, s['path']): err = 'ROFS3 has its own version of this file, which would cover this one.'
        if not os.path.exists(pre_asset(s)): continue            # not supplied, see assets/README.md
        size = os.path.getsize(pre_asset(s))
        out.append({'s': s, 'on': s['id'] in on, 'error': err, 'size': size,
                    'delta': size + 64 - (os.path.getsize(big.disk(top_store(bm, s['path']))) if f else 0)})
    return out


def top_store(m, path):
    parts = rom_parts(path); d = find_dir(m, parts[:-1])
    return store_of(d, find_file(d, parts[-1], False))


def pre_disk(proj, i): return os.path.join(pre_dir(proj), i['id'] + '.sis')


def pre_script(proj, top, name):
    """start-up script as the phone sees it (highest layer that has it)"""
    path = preinstall.SC + name
    t = top_text(top, top.man(), path)
    if t is None and not top_hidden(top.man(), path): t = lower_text(lower_parts_of(proj, top), path)
    return t


def pre_layers(proj):
    """(top layer, the core layer with room or None); the top one is None when this firmware cannot do it"""
    top = top_part(proj)
    if not top or top.id != 'rofs3': return None, None
    low = {p.id: p for p in lower_parts_of(proj, top)}
    if not any(locate_or_none(p.man(), preinstall.STARTER) for p in [top, *low.values()]): return None, None
    texts = lambda n: (pre_script(proj, top, n) or {}).get('text')
    if texts('install') is None or not preinstall.reaches_install(texts): return None, None
    return top, low.get('rofs1')


def locate_or_none(m, path):
    parts = rom_parts(path)
    d = find_dir(m, parts[:-1])
    return d and find_file(d, parts[-1], False)


PRE_SIZE = {}


def pre_room(part):
    """bytes left in a partition as it is now (the packed size is kept until the workspace changes)"""
    m = part.man()
    h = hashlib.md5(json.dumps(m, sort_keys=True).encode())
    for d in m['dirs']:
        for f in d['files']:
            if not f.get('hidden'): h.update(b'%d,' % os.path.getsize(part.disk(store_of(d, f))))
    if PRE_SIZE.get(part.d, (None,))[0] != h.digest():
        PRE_SIZE[part.d] = (h.digest(), packed_size(part, []))
    return part_layout(part)['capacity'] - PRE_SIZE[part.d][1] - PRE_SPARE


def pre_freeable(top, big):
    """files of the core layer that the top layer hides: [(size, path)], biggest first"""
    hid = set((d['path'] + f['name']).lower() for d in top.man()['dirs'] for f in d['files'] if f.get('hidden'))
    out = []
    for d in big.man()['dirs']:
        for f in d['files']:
            p = d['path'] + f['name']
            if f.get('hidden') or p.lower() not in hid or not p.lower().endswith(preinstall.FREE_EXT): continue
            n = os.path.getsize(big.disk(store_of(d, f)))
            if n >= preinstall.FREE_MIN: out.append((n, p))
    return sorted(out, key=lambda x: (-x[0], x[1]))


def pre_plan(proj):
    """where every package goes -> dict, or None when the firmware cannot install packages at start-up"""
    top, big = pre_layers(proj)
    if not top: return None
    items = pre_items(proj)
    spare = pre_freeable(top, big) if big else []
    swaps = swap_state(proj, top, big)
    extra = sum(s['delta'] for s in swaps if s['on'] and not s['error'])          # may be below zero
    own = {top.id: max(0, pre_room(top) - 900 * len(items))}                  # script lines and markers
    if big: own[big.id] = pre_room(big) - extra
    free = dict(own)
    if big: free[big.id] += sum(n for n, _ in spare)
    swaps_fit = not big or free[big.id] >= 0
    if big: free[big.id] = max(0, free[big.id])
    places = preinstall.place(items, list(free.items()))
    used = {l: sum(i['size'] + 64 for i in items if places.get(i['id']) == l) for l in free}
    drop = []
    if big:
        need = used[big.id] - own[big.id]
        for n, p in spare:
            if need <= 0: break
            drop.append(p); need -= n
    return {'top': top, 'big': big, 'items': items, 'places': places, 'free': free, 'used': used, 'drop': drop,
            'swaps': swaps, 'swaps_fit': swaps_fit}


def pre_state(proj):
    pl = pre_plan(proj)
    if not pl: return None
    return {'items': [dict(i, place=pl['places'].get(i['id']), phone=preinstall.phone_path(i)) for i in pl['items']],
            'layers': [{'id': l, 'free': pl['free'][l], 'used': pl['used'][l]} for l in pl['free']],
            'swaps': [{'id': s['s']['id'], 'label': s['s']['label'], 'desc': s['s']['desc'], 'path': s['s']['path'], 'size': s['size'],
                       'on': s['on'], 'error': s['error']} for s in pl['swaps']], 'swaps_fit': pl['swaps_fit'],
            'parts': pre_parts(pl), 'dropped': pl['drop'], 'mass_dir': preinstall.MASS_DIR.upper()[:3] + 'Preinstall'}


def pre_parts(pl):
    """partitions a build has to change"""
    on = [s['s']['id'] for s in pl['swaps'] if s['on']]
    return sorted({l for l in pl['places'].values() if l} | ({pl['top'].id} if pl['items'] or 'certs' in on else set())
                  | ({pl['big'].id} if on else set()))


VERSION_TXT = '/resource/versions/customersw.txt'         # "Custom version" of *#0000# and About
VERSION_TITLE = re.compile(r"[A-Za-z0-9][A-Za-z0-9 .,_()+'&!#-]{0,39}")      # the phone's version texts hold 64 characters
VERSION_DATE = re.compile(r'\d{4}-\d\d-\d\d(?: \d\d:\d\d)?')


def version_text(proj):
    """(top layer, its version file) when that has a date to replace, else (None, None)"""
    top = top_part(proj)
    t = top_text(top, top.man(), VERSION_TXT) if top else None
    return (top, t) if t and VERSION_DATE.search(t['text']) else (None, None)


def version_stamp(proj, pre, work, stamp, title=None):
    """put the build's date and the user's firmware name into the version text of the image (not of the workspace); -> the new text or None"""
    top, t = version_text(proj)
    if not top: return None
    if top.id not in pre:
        part = pre[top.id] = Part(proj, top.info)
        part.rofs = os.path.join(work, 'pre-' + top.id); part.files = os.path.join(part.rofs, 'files')
        shutil.copytree(top.rofs, part.rofs, copy_function=os.link)
    part = pre[top.id]; m = part.man()
    text = t['text']
    if title: text = title + ' \\n' + VERSION_DATE.search(text).group()      # the phone's line break is a written \n
    if stamp: text = VERSION_DATE.sub(lambda _: stamp, text)
    data = encode_text(text, t['encoding'], t['bom'], t['crlf'])

    def w(dst):
        os.unlink(dst)                                     # a hard link to the workspace's file
        with open(dst, 'wb') as f: f.write(data)
    op_put(part, m, rom_parts(VERSION_TXT), w)
    part.save_man(m)                                       # replaces the link, never writes through it
    return text.replace('\\n', ' ').strip()


def pre_overlay(proj, work):
    """-> ({part id: Part on a temporary tree with the packages in it}, summary for the build result)"""
    if not pre_items(proj) and not pre_swaps(proj): return {}, None
    pl = pre_plan(proj)
    if not pl: raise HTTPError(400, 'This firmware no longer runs the start-up script that installs packages (%s). '
                                    'Put the script back, or remove the packages from the Packages tab.' % preinstall.SCRIPT)
    items = pl['items']
    swaps = [s for s in pl['swaps'] if s['on']]
    bad = [s['s']['label'] + ': ' + s['error'] for s in swaps if s['error']]
    if bad: raise HTTPError(400, 'Clear this tick in the Packages tab. ' + ' '.join(bad))
    if not pl['swaps_fit']: raise HTTPError(400, 'No room in core.fpsx for the newer system files. Clear one in the Packages tab.')
    certs = any(s['s']['id'] == 'certs' for s in swaps)
    bad = [i['name'] for i in items if i['where'] == 'rom' and not pl['places'][i['id']]]
    if bad: raise HTTPError(400, 'No room in the firmware for: %s. Remove a package, or set it to "From mass memory" in the Packages tab.' % ', '.join(bad))
    out = {}
    for pid in pre_parts(pl):
        src = pl['top'] if pid == pl['top'].id else pl['big']
        part = Part(proj, src.info)
        part.rofs = os.path.join(work, 'pre-' + pid)
        part.files = os.path.join(part.rofs, 'files')
        shutil.copytree(src.rofs, part.rofs, copy_function=os.link)
        m = src.man()

        def put(path, data, part=part, m=m):
            def w(dst):
                if os.path.exists(dst): os.unlink(dst)          # never write through a hard link
                if isinstance(data, bytes):
                    with open(dst, 'wb') as f: f.write(data)
                else: shutil.copyfile(data['link'], dst)
            op_put(part, m, rom_parts(path), w)
        for p in pl['drop'] if pid != pl['top'].id else (): op_delete(part, m, rom_parts(p), False)
        for s in swaps if pl['big'] and pid == pl['big'].id else (): put(s['s']['path'], {'link': pre_asset(s['s'])})
        for i in items:
            if pl['places'].get(i['id']) == pid: put(preinstall.ROM_DIR + i['file'], {'link': pre_disk(proj, i)})
        if pid == pl['top'].id:
            if certs: put(preinstall.MARK_DIR + preinstall.CERTS_MARK, b'1')
            for i in items:
                for k in preinstall.markers(i): put(preinstall.MARK_DIR + k, b'1')
            t = pre_script(proj, pl['top'], 'install')
            put(preinstall.SCRIPT, encode_text(preinstall.script(t['text'], items, certs), t['encoding'], t['bom'], True))
        os.unlink(os.path.join(part.rofs, 'manifest.json'))     # hard link to the workspace's own
        part.save_man(m)
        out[pid] = part
    return out, pre_summary(pl)


def pre_summary(pl):
    return {'sig': pre_sig(pl['items']), 'swaps': [s['s']['id'] for s in pl['swaps'] if s['on']],
            'swap_names': [s['s']['label'] for s in pl['swaps'] if s['on']], 'dropped': len(pl['drop']),
            'items': [{'name': i['name'], 'drive': i['drive'], 'place': pl['places'].get(i['id']) or 'mass'} for i in pl['items']]}


def pre_sig(items): return [[i['id'], i['drive'], i['where']] for i in items]


def api_pre_upload(h, q, name):
    proj = Project(name)
    fn = os.path.basename(q.get('filename', '').replace('\\', '/'))
    if not fn.lower().endswith(('.sis', '.sisx')): raise HTTPError(400, '%s: choose a .sis or .sisx file' % (fn or 'upload'))
    if h.body_len() > PRE_MAX: raise HTTPError(413, '%s: larger than %d MB' % (fn, PRE_MAX >> 20))
    fd, tmp = tempfile.mkstemp(dir=proj.d, prefix='.sis-'); os.close(fd)
    try:
        h.stream_body_to(tmp)
        with open(tmp, 'rb') as f: b = f.read()
        try: info = preinstall.read_sis(b)
        except (preinstall.Bad, struct.error) as e: raise HTTPError(400, '%s: %s' % (fn, e if isinstance(e, preinstall.Bad) else 'the file is damaged'))
        with LOCK:
            if not pre_layers(proj)[0]: raise HTTPError(400, 'This firmware has no start-up script that can install packages')
            items = pre_items(proj)
            new = {'id': preinstall.content_id(b), 'size': len(b), 'filename': fn, 'drive': 'c', 'where': 'rom',
                   'file': preinstall.slug(info['name'], info['uid']) + '.sis', **info}
            # the same program again (another version): take the place of the old one
            same = lambda i: i['uid'] == new['uid'] and i['name'] == new['name']
            old = next((i for i in items if same(i) or i['id'] == new['id']), None)
            if old: new.update(drive=old['drive'], where=old['where'])
            elif any(i['file'].lower() == new['file'].lower() for i in items): new['file'] = new['id'] + '.sis'
            os.makedirs(pre_dir(proj), exist_ok=True)
            os.replace(tmp, pre_disk(proj, new))
            pre_save(proj, [new if i is old else i for i in items] if old else items + [new])
            if old and old['id'] != new['id']: os.unlink(pre_disk(proj, old))
            pl = pre_plan(proj)
            if new['where'] == 'rom' and not pl['places'][new['id']]:        # does not fit: install it from the mass memory
                new['where'] = 'mass'
                pre_save(proj, [dict(i, where='mass') if i['id'] == new['id'] else i for i in pl['items']])
            st = pre_state(proj)
    finally:
        if os.path.exists(tmp): os.unlink(tmp)
    h.send_json({'item': new, 'replaced': bool(old), 'state': st})


def api_pre_set(h, q, name):
    """{id, drive?: c|e, where?: rom|mass, remove?: true} or {swap: id, on: bool}"""
    b = h.body_json()
    with LOCK:
        proj = Project(name)
        if 'swap' in b:
            top, big = pre_layers(proj)
            s = next((s for s in (swap_state(proj, top, big) if top else []) if s['s']['id'] == b['swap']), None)
            if not s or type(b.get('on')) is not bool: raise HTTPError(400, 'bad choice')
            if b['on'] and s['error']: raise HTTPError(400, s['error'])
            was = pre_swaps(proj)
            pre_save(proj, swaps=[x['id'] for x in preinstall.SWAPS if (b['on'] if x['id'] == b['swap'] else x['id'] in was)])
            st = pre_state(proj)
            if b['on'] and (not st['swaps_fit'] or any(i['where'] == 'rom' and not i['place'] for i in st['items'])):
                pre_save(proj, swaps=was)
                raise HTTPError(400, 'No room in core.fpsx for this together with the packages. Remove a package, or set one to "From mass memory".')
            return h.send_json(st)
        items = pre_items(proj)
        i = next((i for i in items if i['id'] == b.get('id')), None)
        if not i: raise HTTPError(404, 'no such package')
        if b.get('remove') is True:
            items.remove(i)
        else:
            if b.get('drive', 'c') not in ('c', 'e') or b.get('where', 'rom') not in ('rom', 'mass'): raise HTTPError(400, 'bad choice')
            i.update({k: b[k] for k in ('drive', 'where') if k in b})
        pre_save(proj, items)
        if b.get('remove') is True and os.path.exists(pre_disk(proj, i)): os.unlink(pre_disk(proj, i))
        st = pre_state(proj)
    h.send_json(st)


def api_pre_file(h, q, name):
    proj = Project(name)
    i = next((i for i in pre_items(proj) if i['id'] == q.get('id')), None)
    if not i: raise HTTPError(404, 'no such package')
    h.send_file(pre_disk(proj, i), i['file'])


def imports_rec(part):
    p = os.path.join(part.d, 'imports.json')
    rec = jload(p) if os.path.exists(p) else {}
    m = part.man()
    have = set((d['path'] + f['name']).lower() for d in m['dirs'] for f in d['files'] if not f.get('hidden'))
    return {k: r for k, r in rec.items() if any(f['path'].lower() in have for f in r['files'])}


def save_imports(part, rec): jsave(os.path.join(part.d, 'imports.json'), rec)


def import_target(proj, pid):
    top = top_part(proj)
    if not top or top.id != pid and not (layer_no(pid) is not None and layer_no(pid) < layer_no(top.id)):
        raise HTTPError(400, 'import works on ROFS partitions only')
    return top


def norm_paths(paths):
    out = []
    for p in paths or []:
        p = '/' + str(p).strip().replace('\\', '/').lstrip('/')
        if re.match(r'^/?[a-zA-Z]:/', p.lstrip('/')): p = '/' + p.lstrip('/')[3:]   # z:\sys\bin\x -> /sys/bin/x
        if p != '/' and '..' not in p.split('/') and p not in out: out.append(p)
    return out[:50]


def custom_key(src_proj, paths):
    return '%s:custom:%s' % (src_proj.name, hashlib.sha1('\n'.join(sorted(p.lower() for p in paths)).encode()).hexdigest()[:10])


def custom_name(paths):
    return paths[0].rstrip('/').rsplit('/', 1)[-1] + ('/' if paths[0].endswith('/') else '') + \
        (' + %d more' % (len(paths) - 1) if len(paths) > 1 else '')


def import_plans(src_proj, tgt_proj, keys=None, paths=None):
    """keys: None = everything offered; else the subset (lower-case app keys / feature keys) to plan"""
    src, tgt = project_view(src_proj), project_view(tgt_proj)
    plans = []

    def mk(*a, **k):
        try:
            plans.append(importer.Plan(src, tgt, *a, **k))
        except Exception:                          # analysis must never take the page down
            traceback.print_exc()
    for f, seeds in importer.feature_candidates(src, tgt):
        if keys is None or f['key'] in keys:
            mk('%s:%s' % (src_proj.name, f['key']), seeds=seeds, name=f['name'], kind='feature', note=f['note'])
    for key, reg in importer.candidates(src, tgt):
        if keys is None or key in keys:
            mk('%s:%s' % (src_proj.name, key), reg)
    if paths:
        mk(custom_key(src_proj, paths), seeds=paths, name=custom_name(paths), kind='custom')
    return src, tgt, plans


def api_import(h, q, name, pid):
    proj = Project(name)
    with LOCK:
        part = import_target(proj, pid)
        rec = imports_rec(part)
        res = {'target': part.id, 'imported': [dict(key=k, kind=r.get('kind', 'app'), **{x: r[x] for x in ('name', 'from', 'level', 'size')},
                                                   files=len(r['files'])) for k, r in rec.items()],
               'sources': [{'name': n} for n in sorted(os.listdir(WS)) if n != name and
                           os.path.isfile(os.path.join(WS, n, 'meta.json'))]}
        res['space'] = space_info(part, packed_size(part, []))
        src_name = q.get('from')
        if src_name:
            src_proj = Project(src_name)
            if not top_part(src_proj): raise HTTPError(400, 'that project has no ROFS partitions')
            paths = norm_paths((q.get('paths') or '').split('\n')) if q.get('paths') else None
            src, tgt, plans = import_plans(src_proj, proj, set() if q.get('only') == 'custom' else None, paths)
            free = res['space']['grow_max'] - res['space']['size']
            items = [p.summary() for p in plans]
            for it in items:
                if it['size'] > free:       # can never fit, whatever else is chosen
                    it['level'] = 'blocked'
                    it['risks'].insert(0, {'level': 'blocked', 'text': 'Too big: needs %.0f KB, %s has %.0f KB free.'
                                           % (it['size'] / 1024, part.id.upper(), free / 1024)})
            res.update(src_label=src.label, tgt_label=tgt.label,
                       items=sorted(items, key=lambda s: (importer.LEVELS.index(s['level']), s['name'].lower())))
    h.send_json(res)


def api_import_apply(h, q, name, pid):
    proj = Project(name)
    b = h.body_json()
    with LOCK:
        part = import_target(proj, pid)
        rec = imports_rec(part)
        if b.get('remove'):
            res = remove_imports(part, rec, set(b['remove']))
            h.send_json(res); return
        src_proj = Project(b.get('from') or '')
        paths = norm_paths(b.get('paths'))
        ck = custom_key(src_proj, paths) if paths else None
        keys = set(k.split(':', 1)[-1].lower() for k in b.get('add') or [] if k != ck)
        if not keys and not paths: raise HTTPError(400, 'nothing selected')
        src, tgt, plans = import_plans(src_proj, proj, keys, paths if ck in (b.get('add') or []) else None)
        if len(plans) != len(keys) + (1 if ck in (b.get('add') or []) else 0):
            raise HTTPError(400, 'unknown or already present item')
        files = {}
        for p in plans:
            if p.level() == importer.LEVELS.index('blocked'):
                raise HTTPError(400, '%s cannot be imported: %s' % (p.name, next(t for l, t in p.risks if l == 'blocked')))
            for f in p.files.values():
                if f['kind'] != 'same': files.setdefault(f['path'].lower(), (f['path'], f['disk']))
        orig_top = set(v['path'].lower() for v in part.orig_index().values() if not v.get('hidden'))
        clash = [p for p in files if p in orig_top]
        if clash: raise HTTPError(400, 'would overwrite %s\'s own file %s' % (part.id.upper(), files[clash[0]][0]))
        sp = space_info(part, packed_size(part, list(files.values())))
        if b.get('dry'):
            h.send_json({'space': sp, 'files': len(files), 'bytes': sum(os.path.getsize(d) for _, d in files.values())}); return
        if sp['status'] == 'too_big': raise HTTPError(400, 'does not fit: %d bytes, the partition holds at most %d' % (sp['size'], sp['grow_max']))
        m = part.man()
        for path, disk in files.values():
            op_put(part, m, rom_parts(path), lambda dst, s=disk: shutil.copyfile(s, dst))
        part.save_man(m)
        for p in plans:
            s = p.summary()
            rec[p.key] = {'name': p.name, 'kind': p.kind, 'from': src.label + ' (' + src_proj.name + ')', 'level': s['level'], 'size': s['size'],
                          'files': [{'path': f['path']} for f in p.files.values() if f['kind'] != 'same'],
                          'at': time.strftime('%Y-%m-%d %H:%M')}
        save_imports(part, rec)
    msg = '%d item(s) imported: %d files' % (len(plans), len(files))
    if sp['status'] == 'grow':
        msg += '. %s now needs %d more 256 KB block(s): set "grow to" 0x%08x under Build (untested on a phone)' % (
            part.id.upper(), sp['blocks_needed'], GROW_LIMIT.get(part.id, 0))
    h.send_json({'ok': True, 'msg': msg, 'space': sp})


def prune_new_dirs(part, m):
    """remove empty folders that the original image did not have"""
    orig_dirs = set(d['path'].lower() for d in orig_files(part)[1]['dirs'])
    changed = True
    while changed:
        changed = False
        for d in list(m['dirs']):
            if d['path'] != '/' and not d['files'] and not d['subdirs'] and d['path'].lower() not in orig_dirs:
                parent = d['path'].rstrip('/').rsplit('/', 1)[0] + '/'
                pd = next(x for x in m['dirs'] if x['path'] == parent)
                pd['subdirs'] = [s for s in pd['subdirs'] if s['name'].lower() != d['path'].rstrip('/').rsplit('/', 1)[-1].lower()]
                m['dirs'].remove(d); changed = True


def op_restore(part, m, parts):
    """put one path back the way the original image had it: original bytes, original hidden entry, or nothing"""
    if not parts: raise HTTPError(400, 'empty path')
    low = '/' + '/'.join(parts).lower()
    od, om = orig_files(part)
    real = orig_lookup(om).get(low)
    was_hidden = any(v.get('hidden') and v['path'].lower() == low for v in part.orig_index().values())
    d = find_dir(m, parts[:-1])
    cur_real = d and find_file(d, parts[-1], False)
    cur_hid = d and find_file(d, parts[-1], True)
    if real:
        odir, of = real
        src = os.path.join(od, 'files', store_of(odir, of))
        if cur_real and cur_hid: d['files'].remove(cur_hid)
        op_put(part, m, rom_parts(odir['path'] + of['name']), lambda dst: shutil.copyfile(src, dst))
        return 'original file restored'
    if was_hidden:
        if cur_hid and not cur_real: return 'already original'
        op_hide(part, m, parts)
        return 'original hidden entry restored'
    if not (cur_real or cur_hid): raise HTTPError(404, 'not in the original or the current image')
    if cur_real: op_delete(part, m, parts, False)
    if cur_hid: d['files'].remove(cur_hid)
    prune_new_dirs(part, m)
    return 'added file removed' if cur_real else 'hidden entry removed'


def remove_imports(part, rec, keys):
    unknown = keys - set(rec)
    if unknown: raise HTTPError(400, 'not imported: %s' % ', '.join(sorted(unknown)))
    keep = set(f['path'].lower() for k, r in rec.items() if k not in keys for f in r['files'])
    oi = part.orig_index()
    orig_hidden = set(v['path'].lower() for v in oi.values() if v.get('hidden'))
    orig_paths = set(v['path'].lower() for v in oi.values() if not v.get('hidden'))
    m = part.man()
    n = 0
    for k in keys:
        for f in rec[k]['files']:
            low = f['path'].lower()
            if low in keep or low in orig_paths: continue
            parts = rom_parts(f['path'])
            d = find_dir(m, parts[:-1])
            if d and find_file(d, parts[-1], False):
                op_delete(part, m, parts, low in orig_hidden); n += 1
        del rec[k]
    prune_new_dirs(part, m)   # drop folders the import created that are now empty
    part.save_man(m)
    save_imports(part, rec)
    return {'ok': True, 'msg': '%d imported file(s) removed' % n}


ROUTES = [
    ('GET', r'/api/firmware', api_firmware),
    ('GET', r'/api/projects', api_projects),
    ('POST', r'/api/projects', api_create_from_fw),
    ('PUT', r'/api/projects/%s/source' % P, api_create_from_upload),
    ('GET', r'/api/projects/%s' % P, api_project),
    ('DELETE', r'/api/projects/%s' % P, api_delete_project),
    ('POST', r'/api/projects/%s/e7-hid' % P, api_e7_hid),
    ('POST', r'/api/projects/%s/e7-mms-push' % P, api_e7_mms_push),
    ('POST', r'/api/projects/%s/e7-mms-feature' % P, api_e7_mms_feature),
    ('POST', r'/api/projects/%s/lockscreen' % P, api_lockscreen),
    ('POST', r'/api/projects/%s/restart-menu' % P, api_restart_menu),
    ('POST', r'/api/projects/%s/build' % P, api_build),
    ('PUT', r'/api/projects/%s/preinstall' % P, api_pre_upload),
    ('POST', r'/api/projects/%s/preinstall' % P, api_pre_set),
    ('GET', r'/api/projects/%s/preinstall/file' % P, api_pre_file),
    ('GET', r'/api/projects/%s/download' % P, api_download),
    ('GET', r'/api/projects/%s/outputs' % P, api_outputs),
    ('POST', r'/api/projects/%s/parts/%s/reset' % (P, PART), api_reset),
    ('GET', r'/api/projects/%s/parts/%s/tree' % (P, PART), api_tree),
    ('GET', r'/api/projects/%s/parts/%s/info' % (P, PART), api_info),
    ('GET', r'/api/projects/%s/parts/%s/raw' % (P, PART), api_raw_get),
    ('PUT', r'/api/projects/%s/parts/%s/raw' % (P, PART), api_raw_put),
    ('POST', r'/api/projects/%s/parts/%s/text' % (P, PART), api_text_save),
    ('POST', r'/api/projects/%s/parts/%s/op' % (P, PART), api_op),
    ('GET', r'/api/projects/%s/parts/%s/components' % (P, PART), api_components),
    ('POST', r'/api/projects/%s/parts/%s/components' % (P, PART), api_components_apply),
    ('GET', r'/api/projects/%s/parts/%s/import' % (P, PART), api_import),
    ('POST', r'/api/projects/%s/parts/%s/import' % (P, PART), api_import_apply),
]


class Handler(BaseHTTPRequestHandler):
    server_version = 'ROFSEditor/2.0'
    protocol_version = 'HTTP/1.1'

    def log_message(self, fmt, *args):
        sys.stderr.write('%s %s\n' % (self.log_date_time_string(), fmt % args))

    def send_json(self, obj, code=200):
        b = json.dumps(obj).encode()
        self.send_response(code)
        self.send_header('Content-Type', 'application/json')
        self.send_header('Content-Length', str(len(b)))
        self.send_header('Cache-Control', 'no-store')
        self.end_headers()
        self.wfile.write(b)

    def send_file(self, fp, download_name, ctype='application/octet-stream'):
        size = os.path.getsize(fp)
        ascii_name = re.sub(r'[^A-Za-z0-9._()+-]', '_', download_name)
        self.send_response(200)
        self.send_header('Content-Type', ctype)
        self.send_header('Content-Length', str(size))
        self.send_header('Content-Disposition', 'attachment; filename="%s"; filename*=UTF-8\'\'%s'
                         % (ascii_name, quote(download_name)))
        self.end_headers()
        with open(fp, 'rb') as f: shutil.copyfileobj(f, self.wfile, CHUNK)

    def body_len(self):
        try: return int(self.headers.get('Content-Length', '0'))
        except ValueError: raise HTTPError(400, 'bad Content-Length')

    def body_json(self):
        n = self.body_len()
        if n > 16 << 20: raise HTTPError(413, 'too large')
        try: return json.loads(self.rfile.read(n) or b'{}')
        except ValueError: raise HTTPError(400, 'bad JSON')

    def stream_body_to(self, path):
        n = self.body_len()
        with open(path, 'wb') as f:
            while n > 0:
                c = self.rfile.read(min(CHUNK, n))
                if not c: raise HTTPError(400, 'upload interrupted')
                f.write(c); n -= len(c)

    def handle_any(self, method):
        u = urlparse(self.path)
        q = {k: v[0] for k, v in parse_qs(u.query).items()}
        try:
            host = (self.headers.get('Host') or '').lower()
            hn = host[1:host.index(']')] if host.startswith('[') else host.rsplit(':', 1)[0] if ':' in host else host
            if ALLOWED_HOSTS and hn not in ALLOWED_HOSTS:
                raise HTTPError(403, 'host not allowed (set ALLOWED_HOSTS)')
            if method != 'GET' and self.headers.get('X-ROFS') != '1':   # blocks cross-site form posts
                raise HTTPError(403, 'missing X-ROFS header')
            mp = re.fullmatch(r'/lockscreen-preview/(sans|title|digi|off)\.jpg', u.path)
            if method == 'GET' and mp:                     # emulator renders of the restyled lock screen per clock style
                with open(os.path.join(STATIC, 'lockscreen', mp.group(1) + '.jpg'), 'rb') as f: b = f.read()
                self.send_response(200)
                self.send_header('Content-Type', 'image/jpeg')
                self.send_header('Content-Length', str(len(b)))
                self.send_header('Cache-Control', 'max-age=3600')
                self.end_headers(); self.wfile.write(b)
                return
            if method == 'GET' and u.path in ('/', '/index.html'):
                with open(os.path.join(STATIC, 'index.html'), 'rb') as f: b = f.read()
                self.send_response(200)
                self.send_header('Content-Type', 'text/html; charset=utf-8')
                self.send_header('Content-Length', str(len(b)))
                self.send_header('Cache-Control', 'no-store')            # always the current UI after an update
                self.send_header('Content-Security-Policy', "default-src 'self'; style-src 'self' 'unsafe-inline'; script-src 'self' 'unsafe-inline'; img-src 'self' data:")
                self.end_headers(); self.wfile.write(b)
                return
            for m, rx, fn in ROUTES:
                mm = re.fullmatch(rx, u.path)
                if m == method and mm:
                    return fn(self, q, *mm.groups())
            raise HTTPError(404, 'not found')
        except HTTPError as e:
            self.close_connection = True
            self.send_json({'error': e.msg}, e.code)
        except Exception as e:
            traceback.print_exc()
            self.close_connection = True
            self.send_json({'error': '%s: %s' % (type(e).__name__, e)}, 500)

    def do_GET(self): self.handle_any('GET')
    def do_POST(self): self.handle_any('POST')
    def do_PUT(self): self.handle_any('PUT')
    def do_DELETE(self): self.handle_any('DELETE')


if __name__ == '__main__':
    ap = argparse.ArgumentParser()
    ap.add_argument('--host', default='127.0.0.1')
    ap.add_argument('--port', type=int, default=8626)
    a = ap.parse_args()
    os.makedirs(WS, exist_ok=True)
    print('ROFS editor on http://%s:%d  workspace=%s  firmware=%s' % (a.host, a.port, WS, FW), flush=True)
    ThreadingHTTPServer((a.host, a.port), Handler).serve_forever()
