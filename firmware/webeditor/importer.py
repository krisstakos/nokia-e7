"""Copy an app from one firmware (source project) into another (target top layer, e.g. ROFS3).

Pure analysis: works on two "views" (every visible file of a project, highest layer wins, hidden entries
remove lower files) plus the raw core images (XIP, not unpacked) for "is this file in the core?" checks.
The plan for an app is the whole tree it needs: registration, program, resources, private folder, the DLLs
the target lacks (recursively, through E32 import tables), files referenced by name inside the binaries,
ECOM plugin registrations, start-up entries and QML modules. Every DLL the target already has is checked
for version (major equal, minor >=) and export count (>= highest imported ordinal).
"""
import hashlib, os, re, struct
import e32decomp

APP_REG_DIR = '/private/10003a3f/import/apps/'
STARTUP_DIR = '/private/101f875a/import/'
SYSTEM_CAPS = ['TCB', 'AllFiles', 'DiskAdmin', 'DRM', 'CommDD', 'MultimediaDD', 'PowerMgmt', 'NetworkControl',
               'TrustedUI', 'ProtServ', 'SurroundingsDD']
CAPS = ['TCB', 'CommDD', 'PowerMgmt', 'MultimediaDD', 'ReadDeviceData', 'WriteDeviceData', 'DRM',
        'TrustedUI', 'ProtServ', 'DiskAdmin', 'NetworkControl', 'AllFiles', 'SwEvent', 'NetworkServices',
        'LocalServices', 'ReadUserData', 'WriteUserData', 'Location', 'SurroundingsDD', 'UserEnvironment']
LEVELS = ['low', 'medium', 'high', 'blocked']
QML_BUILTIN = {'qtquick', 'qt'}
MAX_DIR_FILES = 300


def md5(fp):
    h = hashlib.md5()
    with open(fp, 'rb') as fh:
        for b in iter(lambda: fh.read(1 << 20), b''): h.update(b)
    return h.hexdigest()


class View:
    """files: {lower path: (path, disk path, layer id)}; core: set of lower-case file names in the core image"""
    def __init__(self, label, files, core=frozenset()):
        self.label, self.files, self.core = label, files, core
        self.dirs = {}
        for low, v in files.items():
            self.dirs.setdefault(low.rsplit('/', 1)[0] + '/', []).append(low)
        self._e32 = {}

    def get(self, path): return self.files.get(path.lower())

    def in_dir(self, d):
        d = d.lower()
        return [low for k, lst in self.dirs.items() if k.startswith(d) for low in lst]

    def in_core(self, name): return name.lower() in self.core

    def e32(self, path):
        low = path.lower()
        if low not in self._e32:
            v = self.files.get(low)
            self._e32[low] = parse_e32(v[1]) if v else None
        return self._e32[low]


def parse_e32(fp):
    with open(fp, 'rb') as fh: b = fh.read()
    if len(b) < 0x9c or b[16:20] != b'EPOC': return None
    try:
        img = e32decomp.decompress(b)[0]
    except Exception:
        return {'error': 'cannot decompress'}
    u = lambda o: struct.unpack_from('<I', img, o)[0]
    flags, ver, exports, code_off, imp_off, refs = u(0x2c), u(0x18), u(0x5c), u(0x64), u(0x6c), u(0x54)
    sid, c0 = u(0x80), u(0x88)
    elf = (flags >> 28) & 0xf == 1
    imports = []
    try:
        p = imp_off + 4
        for _ in range(refs if imp_off else 0):
            no, c = struct.unpack_from('<Ii', img, p)
            vals = struct.unpack_from('<%dI' % c, img, p + 8); p += 8 + 4 * c
            raw = img[imp_off + no:].split(b'\0')[0].decode('latin1')
            m = re.match(r'([^{\[.]+)(?:\{([0-9a-fA-F]{8})\})?(?:\[[0-9a-fA-F]+\])?(\.\w+)?$', raw)
            base, v, ext = (m.group(1), m.group(2), m.group(3) or '.dll') if m else (raw, None, '.dll')
            ords = [(struct.unpack_from('<I', img, code_off + o)[0] if elf else o) & 0xffff for o in vals]
            imports.append({'file': (base + ext).lower(), 'ver': int(v, 16) if v else None, 'max_ord': max(ords or [0])})
    except struct.error:
        return {'error': 'bad import table'}
    strs = set(s.decode('latin1') for s in re.findall(rb'[\x20-\x7e]{4,}', img))
    strs |= set(s.decode('utf-16-le') for s in re.findall(rb'(?:[\x20-\x7e]\x00){4,}', img))
    return {'uid1': u(0), 'uid3': u(8), 'sid': sid, 'ver': ver, 'exports': exports, 'imports': imports,
            'caps': [n for i, n in enumerate(CAPS) if c0 >> i & 1], 'strings': strs}


def parse_reg(fp):
    with open(fp, 'rb') as fh: b = fh.read()
    uid3 = struct.unpack_from('<I', b, 8)[0] if len(b) >= 12 else 0
    toks = [t.decode('latin1') for t in re.findall(rb'[\x20-\x7e]{3,}', b[16:])]
    exe = next((t for t in toks if not t.startswith('\\') and re.fullmatch(r'[\w!\-. ]+', t)), None)
    loc = next((t for t in toks if t.startswith('\\')), None)
    return {'uid3': uid3, 'exe': exe, 'loc': loc}


def ver_str(v): return '%d.%d' % (v >> 16, v & 0xffff) if v is not None else '?'


class Plan:
    def __init__(self, src, tgt, key, reg_low=None, seeds=None, name=None, kind='app', note=''):
        """an app (reg_low = its registration) or a bundle of files/folders (seeds = source paths, folders end in /)"""
        self.src, self.tgt, self.key, self.kind, self.note = src, tgt, key, kind, note
        self.files = {}          # target path lower -> dict
        self.risks = []          # (level, text)
        self.deps = []           # DLLs the target already has: {file, where, ok, note}
        self.todo = []
        self.caps = {}           # exe name -> system capabilities
        self.uid3, self.exe, self.name = 0, None, name
        if reg_low: self.init_app(reg_low)
        else:
            for sp in seeds or []:
                if not sp.endswith('/') and not src.get(sp) and src.in_dir(sp + '/'): sp += '/'   # a folder typed without /
                if sp.endswith('/'):
                    lst = src.in_dir(sp)
                    if not lst: self.risk('blocked', '%s has no folder %s.' % (src.label, sp))
                    for low in sorted(lst): self.add(src.files[low][0], 'chosen' if kind == 'custom' else 'part of this feature', None)
                elif not self.add(sp, 'chosen' if kind == 'custom' else 'part of this feature', None):
                    self.risk('blocked', '%s has no file %s.' % (src.label, sp))
                elif kind == 'custom' and re.match(r'^/sys/bin/[^/]+\.exe$', sp, re.I):
                    reg = APP_REG_DIR + sp.rsplit('/', 1)[-1][:-4].lower() + '_reg.rsc'
                    if src.get(reg) and not tgt.get(reg):     # a program with a menu icon: bring the whole app
                        keep = self.name
                        self.init_app(reg)
                        self.name, self.uid3 = keep, self.uid3
            if note: self.risk('medium', note)
        while self.todo: self.process(self.todo.pop(0))
        self.startup()
        if reg_low: self.check_clashes()
        if self.caps:
            allc = sorted({c for v in self.caps.values() for c in v}, key=SYSTEM_CAPS.index)
            who = sorted(self.caps)
            self.risk('medium', '%s %s system capabilities (%s): %s can change protected system settings and files.'
                      % (', '.join(who), 'has' if len(who) == 1 else 'have', ', '.join(allc), 'it' if len(who) == 1 else 'they'))
        if not any(f['kind'] != 'same' for f in self.files.values()) and self.level() < 3:
            self.risk('blocked', 'Nothing to copy: %s already has all of it, identical.' % tgt.label)

    def init_app(self, reg_low):
        src, tgt = self.src, self.tgt
        reg = src.get(reg_low)
        info = parse_reg(reg[1])
        self.uid3, self.exe = info['uid3'], (info['exe'] or reg_low.rsplit('/', 1)[-1][:-8])
        self.name = self.exe
        self.add(reg[0], 'menu registration (puts the icon in the menu)', None)
        exe_path = '/sys/bin/%s.exe' % self.exe
        if not self.add(exe_path, 'the program', None):
            self.risk('blocked', 'The program %s.exe is not in %s.' % (self.exe, src.label))
        if info['loc']: self.add_resource(info['loc'].replace('\\', '/') + '.rsc', 'menu name and icon (localised resource)', 'registration')
        stem = self.exe.lower()
        for low in src.in_dir('/resource/apps/'):
            nm = low.rsplit('/', 1)[-1]
            if nm.startswith(stem) and len(nm) > len(stem) and nm[len(stem)] in '._':
                base = re.sub(r'\.(r|o)\d+$', '.rsc', src.files[low][0])
                self.add_resource(base, "the app's resources/icons", None)
        for low in src.in_dir('/sys/bin/'):           # app plugins, e.g. FooEngine.dll / Foo_plugin.dll
            nm = low.rsplit('/', 1)[-1]
            if nm.endswith('.dll') and nm.startswith(stem) and nm != stem + '.dll' and not tgt.get(low):
                self.add(src.files[low][0], 'plugin/engine of the app (same name prefix)', None)

    # -------------------------------------------------------------- helpers
    def risk(self, level, text):
        if (level, text) not in self.risks: self.risks.append((level, text))

    def add(self, path, reason, parent, src_entry=None, note=''):
        """add a source file to the tree under its own path; returns True if the source has it"""
        e = src_entry or self.src.get(path)
        if not e: return False
        low = path.lower()
        if low in self.files: return True
        t = self.tgt.get(path)
        kind = 'new'
        if t:
            same = os.path.getsize(t[1]) == os.path.getsize(e[1]) and md5(t[1]) == md5(e[1])
            kind = 'same' if same else 'replace'
        self.files[low] = {'path': path if not src_entry else path, 'from': e[0], 'disk': e[1], 'src_layer': e[2],
                           'size': os.path.getsize(e[1]), 'reason': reason, 'parent': parent, 'kind': kind,
                           'tgt_layer': t[2] if t else None, 'note': note}
        if kind == 'replace':
            sysbin = low.startswith('/sys/bin/')
            self.risk('high' if sysbin else 'medium',
                      'Replaces %s %s with %s\'s version%s.' % (self.tgt.label, path, self.src.label,
                      ': every program using it gets the other firmware\'s build' if sysbin else ''))
        if kind != 'same' and low.startswith('/sys/bin/'): self.todo.append(low)
        if kind != 'same' and low.endswith('.qml'): self.todo.append(low)
        return True

    def add_resource(self, path, reason, parent):
        """resource with language fallback: X.rsc, else X.r01 (stored as X.rsc so every language finds it)"""
        if self.src.get(path): return self.add(self.src.get(path)[0], reason, parent)
        base = path[:-4].lower()
        d = base.rsplit('/', 1)[0] + '/'
        variants = sorted((low for low in self.src.dirs.get(d, []) if re.fullmatch(re.escape(base) + r'\.r(\d+)', low)),
                          key=lambda x: (x[-3:] != 'r01', int(re.search(r'\d+$', x).group())))
        if not variants: return False
        if self.tgt.get(path): return True             # target has its own copy; keep it
        self.add(path, reason, parent, src_entry=self.src.files[variants[0]],
                 note='from %s (%s text used for every phone language)' % (self.src.files[variants[0]][0],
                       'English' if variants[0].endswith('.r01') else 'language ' + variants[0].rsplit('.r', 1)[-1]))
        return True

    # -------------------------------------------------------------- per file
    def process(self, low):
        f = self.files[low]
        name = f['path'].rsplit('/', 1)[-1]
        if low.endswith('.qml'): return self.qml(low)
        e = self.src.e32(f['from'])
        if e is None:
            if low.endswith(('.dll', '.exe', '.ldd', '.pdd')): self.risk('medium', '%s could not be read as a Symbian program.' % name)
            return
        if 'error' in e:
            self.risk('medium', '%s: %s; its dependencies are unknown.' % (name, e['error'])); return
        if low.endswith(('.ldd', '.pdd')) or low.endswith('.ext'):
            self.risk('high', '%s is a kernel driver: a bug in it can crash or reboot the whole phone.' % name)
        sys_caps = [c for c in e['caps'] if c in SYSTEM_CAPS] if low.endswith('.exe') else []   # DLLs carry broad caps by design
        if sys_caps: self.caps[name] = sys_caps
        if low.endswith('.exe'):
            for pl in self.src.in_dir('/private/%08x/' % e['sid']):
                self.add(self.src.files[pl][0], "the program's private data folder", name)
        # ECOM plugin registration
        if low.endswith('.dll'):
            reg = '/resource/plugins/' + name[:-4] + '.rsc'
            if self.add(reg, 'ECOM plugin registration', name):
                self.risk('medium', '%s is an ECOM plugin: system services load it, so if it misbehaves other apps can crash too.' % name)
        for imp in e['imports']:
            self.dependency(imp, name)
        self.strings(e['strings'], name)

    def dependency(self, imp, who):
        fn = imp['file']
        p = '/sys/bin/' + fn
        if p in self.files: return
        t = self.tgt.get(p)
        s = self.src.get(p)
        if t:
            te = self.tgt.e32(p)
            note, ok = [], True
            hard = False
            if te and 'error' not in te:
                if imp['max_ord'] > te['exports']:
                    ok = False
                    note.append('uses function #%d, %s\'s copy has only %d' % (imp['max_ord'], self.tgt.label, te['exports']))
                    hard = True
                if imp['ver'] is not None and te['ver'] is not None:
                    if te['ver'] >> 16 == imp['ver'] >> 16 and (te['ver'] & 0xffff) < (imp['ver'] & 0xffff):
                        ok = False; hard = True
                        note.append('needs version %s, %s has the older %s' % (ver_str(imp['ver']), self.tgt.label, ver_str(te['ver'])))
                    elif te['ver'] >> 16 != imp['ver'] >> 16:
                        ok = False
                        note.append('built for version %s, %s has %s' % (ver_str(imp['ver']), self.tgt.label, ver_str(te['ver'])))
            self.deps.append({'file': fn, 'where': t[2], 'ok': ok, 'note': '; '.join(note), 'by': who})
            if hard:
                self.risk('blocked', '%s: %s (%s). The loader refuses to start it.' % (who, fn, '; '.join(note)))
            elif not ok:
                self.risk('high', '%s: %s %s. The Symbian loader normally refuses a different major version, so it will probably not start.'
                          % (who, fn, '; '.join(note)))
            return
        if self.tgt.in_core(fn):
            note = ''
            if s:                    # source replaced a core file with its own ROFS build
                note = '%s ships its own build of it; the program may use functions the stock core copy lacks' % self.src.label
                self.risk('medium', '%s uses %s from %s\'s core, but was built against %s\'s replacement copy. It can\'t be checked; if it lacks a function the program will not start.' % (who, fn, self.tgt.label, self.src.label))
            self.deps.append({'file': fn, 'where': 'core', 'ok': True, 'note': note, 'by': who})
            return
        if s:
            self.add(s[0], 'needed by %s (%s doesn\'t have it)' % (who, self.tgt.label), who)
            return
        if self.src.in_core(fn):
            self.risk('blocked', '%s needs %s, which is inside %s\'s core image. Files in the core cannot be copied.' % (who, fn, self.src.label))
        else:
            self.risk('blocked', '%s needs %s, which neither firmware has.' % (who, fn))
        self.deps.append({'file': fn, 'where': None, 'ok': False, 'note': 'missing', 'by': who})

    def strings(self, strs, who):
        for s in strs:
            # paths on Z: (or without a drive) into ROM folders
            m = re.match(r'^(?:[zZ]:|!:)?(\\(?:resource|private|sys|system|data)\\[^*?<>|"]*)$', s.strip())
            if m:
                p = m.group(1).replace('\\', '/')
                if p.endswith('/'):
                    lst = self.src.in_dir(p)
                    if 0 < len(lst) <= MAX_DIR_FILES and not self.tgt.in_dir(p):
                        for low in lst: self.add(self.src.files[low][0], 'folder named in %s' % who, who)
                    elif len(lst) > MAX_DIR_FILES and not self.tgt.in_dir(p):
                        self.risk('medium', '%s refers to %s (%d files); too big to copy automatically.' % (who, p, len(lst)))
                elif p.lower().endswith('.rsc'):
                    self.add_resource(p, 'named in %s' % who, who)
                elif self.src.get(p) and not self.tgt.get(p):
                    self.add(self.src.get(p)[0], 'named in %s' % who, who)
                continue
        # programs/drivers loaded by name: tokens equal to a source-only /sys/bin file (with or without extension)
        src_bin = getattr(self, '_src_bin', None)
        if src_bin is None:
            src_bin = self._src_bin = {}
            for low in self.src.in_dir('/sys/bin/'):
                nm = low.rsplit('/', 1)[-1]
                if self.tgt.get(low) or self.tgt.in_core(nm): continue
                src_bin[nm] = low                          # "foo.exe" / "foo.dll" spelled out
                stem, ext = nm.rsplit('.', 1) if '.' in nm else (nm, '')
                if ext in ('ldd', 'pdd') and len(stem) >= 4: src_bin.setdefault(stem, low)   # drivers load by bare name
        for s in strs:
            for tok in re.findall(r'[\w!\-]+(?:\.\w{3})?', s):
                low = src_bin.get(tok.lower())
                if low and low not in self.files:
                    self.add(self.src.files[low][0], 'loaded by name from %s' % who, who)

    def qml(self, low):
        f = self.files[low]
        with open(f['disk'], 'rb') as fh: txt = fh.read().decode('utf-8', 'replace')
        for mod in re.findall(r'^\s*import\s+([A-Za-z][\w.]*)\s+\d', txt, re.M):
            if mod.lower() in QML_BUILTIN: continue
            d = '/resource/qt/imports/' + mod.replace('.', '/') + '/'
            if self.tgt.get(d + 'qmldir'): continue
            lst = self.src.in_dir(d)
            if lst:
                for x in lst: self.add(self.src.files[x][0], 'QML module %s used by %s' % (mod, f['path'].rsplit('/', 1)[-1]), f['path'])
                qd = self.src.get(d + 'qmldir')
                if qd:
                    with open(qd[1], 'rb') as fh:
                        for pl in re.findall(r'^\s*plugin\s+(\S+)', fh.read().decode('latin1'), re.M):
                            self.dependency({'file': pl.lower() + '.dll', 'ver': None, 'max_ord': 0}, 'QML module ' + mod)
                self.risk('medium', 'Brings the QML module %s from %s.' % (mod, self.src.label))
            else:
                self.risk('high', 'QML module %s (used by %s) is in neither firmware; that screen will fail to load.' % (mod, f['path'].rsplit('/', 1)[-1]))

    def startup(self):
        exes = [f['path'].rsplit('/', 1)[-1].lower() for f in self.files.values() if f['path'].lower().endswith('.exe')]
        for low in self.src.in_dir(STARTUP_DIR):
            with open(self.src.files[low][1], 'rb') as fh: b = fh.read().lower()
            hit = next((x for x in exes if x.encode('utf-16-le') in b or x.encode() in b), None)
            if hit:
                self.add(self.src.files[low][0], 'starts %s at every boot' % hit, hit)
                self.risk('high', '%s starts at every boot. If it crashes early the phone can get stuck restarting; you would have to reflash.' % hit)

    def check_clashes(self):
        for low in self.tgt.in_dir(APP_REG_DIR):
            if low.rsplit('/', 1)[-1] == self.reg_name(): continue
            try:
                if parse_reg(self.tgt.files[low][1])['uid3'] == self.uid3 and self.uid3:
                    self.risk('blocked', 'App UID 0x%08x is already used by %s in %s.' % (self.uid3, self.tgt.files[low][0], self.tgt.label))
            except OSError:
                pass
        exe = self.tgt.get('/sys/bin/%s.exe' % self.exe)
        if exe and self.files.get(('/sys/bin/%s.exe' % self.exe).lower(), {}).get('kind') == 'replace':
            self.risk('high', '%s already has a different %s.exe; it would be replaced.' % (self.tgt.label, self.exe))

    def reg_name(self):
        return next((f['path'].rsplit('/', 1)[-1].lower() for f in self.files.values()
                     if f['path'].lower().startswith(APP_REG_DIR)), '')

    # -------------------------------------------------------------- result
    def level(self):
        return max((LEVELS.index(l) for l, _ in self.risks), default=0)

    def summary(self):
        lv = LEVELS[self.level()]
        new = [f for f in self.files.values() if f['kind'] != 'same']
        own = sum(1 for f in new if f['reason'] in ('the program', 'menu registration (puts the icon in the menu)'))
        if lv == 'low' and not any(t.startswith('Only adds') for _, t in self.risks):
            self.risks.insert(0, ('low', 'Only adds new files that nothing else on the phone uses; every library it needs is present and compatible. Remove it later from "Imported" below.'))
        return {
            'key': self.key, 'name': self.name, 'exe': self.exe, 'uid3': '0x%08x' % self.uid3 if self.uid3 else '', 'level': lv,
            'kind': self.kind,
            'risks': [{'level': l, 'text': t} for l, t in sorted(self.risks, key=lambda r: -LEVELS.index(r[0]))],
            'size': sum(f['size'] for f in new), 'count': len(new), 'own': own,
            'files': sorted(({k: f[k] for k in ('path', 'from', 'src_layer', 'size', 'reason', 'kind', 'tgt_layer', 'note')}
                             for f in self.files.values()), key=lambda f: (f['kind'] == 'same', f['path'].lower())),
            'deps': sorted(self.deps, key=lambda d: (d['ok'], d['file'])),
        }


def candidates(src, tgt):
    """apps (menu registrations) the source has and the target doesn't -> [(key, reg lower path)]"""
    out = []
    for low in sorted(src.in_dir(APP_REG_DIR)):
        if not low.endswith('_reg.rsc') or tgt.get(low): continue
        out.append((low.rsplit('/', 1)[-1][:-8], low))
    return out


def core_names(blob):
    """file names (lower case) stored as UTF-16 directory entries in a raw core .fpsx (XIP + ROFS1)"""
    return set(m.decode('utf-16-le') for m in re.findall(
        rb'(?:[\x21-\x7e]\x00){1,64}\.\x00(?:[a-z0-9]\x00){2,4}(?![\x21-\x7e]\x00)', blob.lower()))


# Features: named bundles of files (regexes on source paths). Offered when the source has them and the target
# doesn't have identical copies. Folders are taken whole; binaries in them are followed like an app's.
FEATURES = [
    dict(key='f_rompatcher', name='RomPatcher+ with its patches',
         rx=[r'^/sys/bin/(rompatcherplus|rppauto|0rpautostart)\.exe$', r'^/sys/bin/patchers3\.ldd$',
             r'^/resource/apps/rompatcherplus', r'^/data/patches/'],
         note='Patches change system code in memory at fixed places. They were made for the source firmware\'s binaries; switch on only patches whose target files are identical in both firmwares. In Delight it has no menu icon of its own (opened from the Delight app).'),
    dict(key='f_https', name='Modern HTTPS (new TLS libraries + root certificates)',
         rx=[r'^/sys/bin/(ssl|mbedtls|javannssl)\.dll$', r'^/data/shadow/c/cacert\.pem$'],
         note='Replaces the system TLS library. In Reborn a boot script copies cacert.pem to C:; without that script the certificate file stays on Z: only.'),
    dict(key='f_qtnetwork', name='HTTPS for Qt apps (QtNetwork with its own OpenSSL)',
         rx=[r'^/sys/bin/qtnetwork\.dll$'],
         note='A QtNetwork build with OpenSSL 1.0.2u inside, so Qt apps get TLS 1.2 instead of the phone\'s old OpenSSL. '
              'The browser, Java and native apps are not affected (they use the system TLS). Check that the Qt core '
              'libraries (qtcore.dll etc.) are the same in both firmwares. About 1 MB, so it does not fit in a 512 KB ROFS3.'),
    dict(key='f_backupcmd', name='Backup / restore scripts (BackCMD, RestCMD)',
         rx=[r'^/sys/bin/(backcmd|restcmd)\.exe$', r'^/data/(backcmd|restcmd)\.txt$'], note=''),
    dict(key='f_bookmarks', name='Default browser bookmarks', rx=[r'^/data/bookmarkimportsample\.txt$'], note=''),
    dict(key='f_feeds', name='Default news feeds', rx=[r'^/private/1020728e/default_feeds\.xml$'], note=''),
    dict(key='f_widgets', name='Widget installers (Z:\\data\\installs)', rx=[r'^/data/installs/.*\.(wgz|sis|sisx)$'],
         note='Only the installer files. Reborn installs its widgets with a boot script; elsewhere install them by hand from Z:\\data\\installs with a file manager.'),
    dict(key='f_iconsets', name='Widget icon sets (Delight, FP2, original)', rx=[r'^/data/(delight|fp2|original)/'],
         note='Only the icon files; Delight switches between them with its own settings app.'),
    dict(key='f_mapsfix', name='Maps fix (offline maps server setting)', rx=[r'^/data/shadow/c/20029c4a\.txt$'],
         note='Reborn\'s boot script copies this file to C:; without the script it is not used.'),
]


def feature_candidates(src, tgt):
    out = []
    for f in FEATURES:
        hits = sorted(low for low in src.files if any(re.search(r, low) for r in f['rx']))
        if not hits: continue
        if all(tgt.get(h) and os.path.getsize(tgt.get(h)[1]) == os.path.getsize(src.files[h][1]) and
               md5(tgt.get(h)[1]) == md5(src.files[h][1]) for h in hits): continue
        out.append((f, [src.files[h][0] for h in hits]))
    return out
