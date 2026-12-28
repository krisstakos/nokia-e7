"""Preinstalled .sis packages: reading a package, and the start-up script lines that install it.

Reborn's own script engine (rebornstarter.exe, started at every boot) runs the scripts in /private/101F80BE/sc/. Its
"install" command calls the phone's silent installer and waits for it. Read from its code (not from documentation):
  install "file"      C:            install -e "file"   E:
  if -e               true when the previous command failed
  if <path>           true when the file exists
  cp <file> <folder\\> copies a file, cmd <script> continues with another script
"""
import re, struct, zlib, hashlib

SC = '/private/101F80BE/sc/'
STARTER = '/sys/bin/rebornstarter.exe'
SCRIPT = SC + 'install'
ROM_DIR = '/data/installs/pre/'             # packages inside the firmware
MARK_DIR = '/data/shadow/c/'                # marker files, copied to C: by the script
PHONE_MARK = 'c:\\system\\data\\'
MASS_DIR = 'e:\\preinstall\\'               # packages the user copies to the mass memory
TRIES = 3
BEGIN, END = '; packages added by ROFS Editor', '; end of packages'

# Files of a lower layer that the top layer hides are invisible on the phone, so a build may leave them out to make
# room. Only plain app files: never libraries, data or configuration that something may read early.
FREE_EXT = ('.exe', '.mif', '.mbm', '.rsc', '.swf', '.png', '.jpg', '.svg', '.gif', '.mp4', '.mp3', '.wgz')
FREE_MIN = 4096


class Bad(Exception): pass


# Newer versions of system files, taken out of their .sis packages. A build puts them into ROFS1 (core.fpsx) in place of
# the firmware's. stock: md5 of the file it replaces; None = the old one is in the core's ROM, which ROFS1 covers.
SWAPS = [
    {'id': 'wlan', 'path': '/sys/bin/wlanpdd.pdd', 'asset': 'wlanpdd_6.1.1.116.pdd', 'md5': '0ef68dbc5444337832d0181789c39a96', 'stock': None,
     'label': 'Newer Wi-Fi driver', 'desc': "Nokia's own bug-fix release from January 2013 (Wi-Fi chip software 6.1.1.116 instead of 6.1.0.100)."},
    {'id': 'tls13', 'path': '/sys/bin/mbedtls.dll', 'asset': 'mbedtls_1.4.5_tls13.dll', 'md5': '642794148744d5bec62225b0cf093664',
     'stock': '3f50873bbc1fd740a144b0c04035d21c', 'label': 'TLS 1.3 for secure connections',
     'desc': 'The TLS 1.3 version of mbedTLS 1.4.5. Reborn has the TLS 1.2 version. Every secure connection of the browser and the phone\'s own apps goes through it.'},
    {'id': 'certs', 'path': '/data/shadow/c/cacert.pem', 'asset': 'cacert_2026-11.pem', 'md5': '49555e375bd61d74f1b5c466a503751f',
     'stock': '4ca8e1c3e8fc44c3ecd7a1fb9d3a6d03', 'label': 'Newer list of trusted certificates',
     'desc': 'Mozilla\'s list of November 2026 instead of November 2025. Copied to C: once, at the first start.'},
]
CERTS_MARK = 'pre_cacert_2026-11'


# ------------------------------------------------------------------ SIS v9 reading
def _field(b, p):
    """(type, data start, data end, next field) of the SISField at p"""
    if p + 8 > len(b): raise Bad('the file is cut off')
    t, n = struct.unpack_from('<II', b, p); p += 8
    if n & 0x80000000:
        if p + 4 > len(b): raise Bad('the file is cut off')
        n = (n & 0x7fffffff) | struct.unpack_from('<I', b, p)[0] << 31; p += 4
    return t, p, p + n, p + ((n + 3) & ~3)


def _strings(b, p, end):
    """a SISArray of strings (the element type is stored once) or a single SISString"""
    out = []
    et = struct.unpack_from('<I', b, p)[0]; p += 4
    if et != 1: return out
    while p + 4 <= end:
        n = struct.unpack_from('<I', b, p)[0]; p += 4
        if p + n > end: break
        out.append(b[p:p + n].decode('utf-16le', 'replace')); p += (n + 3) & ~3
    return out


def read_sis(b):
    """name, vendor, uid, version and whether it is signed, of a Symbian^3 package; raises Bad"""
    if len(b) < 32: raise Bad('this is not a .sis package')
    u1, _, uid = struct.unpack_from('<III', b, 0)
    if u1 != 0x10201a7a:
        if struct.unpack_from('<I', b, 8)[0] == 0x10000419:
            raise Bad('this package is for phones older than S60 3rd edition')
        raise Bad('this is not a .sis package')
    t, p, end, _ = _field(b, 16)
    if t != 12: raise Bad('unexpected contents')
    if end > len(b): raise Bad('the file is cut off (%d of %d bytes)' % (len(b), end))
    ctrl = None
    while p < end:
        t, s, e, p = _field(b, p)
        if t == 3:
            alg, size = struct.unpack_from('<IQ', b, s)
            if size > 32 << 20: raise Bad('unexpected contents')
            try: ctrl = zlib.decompress(b[s + 12:e]) if alg == 1 else b[s + 12:e]
            except zlib.error: raise Bad('the file is damaged')
            break
    if not ctrl: raise Bad('unexpected contents')
    t, p, end, _ = _field(ctrl, 0)
    if t != 13: raise Bad('unexpected contents')
    t, p, end, _ = _field(ctrl, p)
    if t != 14: raise Bad('unexpected contents')
    names, vendor, ver = [], '', ''
    while p + 8 <= end:
        t, s, e, p = _field(ctrl, p)
        if t == 1: vendor = vendor or ctrl[s:e].decode('utf-16le', 'replace')
        elif t == 2 and not names: names = _strings(ctrl, s, e)
        elif t == 4: ver = '%d.%02d(%d)' % struct.unpack_from('<iii', ctrl, s)
        elif t == 8: break
    signed = re.search(rb'\x17\x0d\d{12}Z\x17\x0d\d{12}Z', ctrl)        # validity dates of a certificate
    return {'uid': '0x%08x' % uid, 'name': (names or ['']) [0].strip() or '0x%08x' % uid, 'vendor': vendor, 'version': ver,
            'signed': bool(signed)}


def slug(name, uid):
    """plain file name, so the script and the phone's file system cannot trip over it"""
    s = re.sub(r'[^A-Za-z0-9.-]+', '_', name).strip('._-')[:32].strip('._-')
    return (s or 'package') + '_' + uid[2:]


def content_id(b): return hashlib.sha1(b).hexdigest()[:10]


def markers(i):
    """marker of a finished package first, then one per failed attempt"""
    return ['pre_' + i['id']] + ['pre_%s_%d' % (i['id'], n) for n in range(1, TRIES)]


def phone_path(i):
    return (MASS_DIR if i['where'] == 'mass' else 'z:' + ROM_DIR.replace('/', '\\')) + i['file']


# ------------------------------------------------------------------ script
def block(i):
    done, *tries = markers(i)
    cp = lambda m: 'cp z:%s%s %s' % (MARK_DIR.replace('/', '\\'), m, PHONE_MARK)
    label = re.sub(r'["\x00-\x1f]', '', i['name'])[:40]
    out = ['if ' + PHONE_MARK + done, 'else', ' if ' + phone_path(i),
           '  install %s"%s"' % ('-e ' if i['drive'] == 'e' else '', phone_path(i)), '  if -e']
    # failed: remember the attempt; after the last one say so and stop trying
    pad = 3
    for t in tries:
        out += [' ' * pad + 'if ' + PHONE_MARK + t]; pad += 1
    out += [' ' * pad + cp(done), ' ' * pad + 'note "%s could not be installed"' % label]
    for t in reversed(tries):
        pad -= 1
        out += [' ' * pad + 'else', ' ' * (pad + 1) + cp(t), ' ' * pad + 'endif']
    return out + ['  else', '   ' + cp(done), '  endif', ' endif', 'endif']


def certs_block():
    """the firmware copies its list to C: only when none is there: replace an older one, once"""
    to = 'c:\\resource\\mbedtls\\cacerts\\'
    return ['if ' + PHONE_MARK + CERTS_MARK, 'else', ' rm ' + to + 'cacert.pem', ' cp z:\\data\\shadow\\c\\cacert.pem ' + to,
            ' cp z:%s%s %s' % (MARK_DIR.replace('/', '\\'), CERTS_MARK, PHONE_MARK), 'endif']


def script(text, items, certs=False):
    """the firmware's install script with the packages' lines at its end"""
    lines = text.replace('\r\n', '\n').rstrip('\n').split('\n')
    # "stop" or a jump to another script would keep the new lines from running: put them before it
    at = next((n for n, l in enumerate(lines) if re.match(r'(stop|abort|cmd)\b', l.strip(), re.I) and not l.startswith(' ')), len(lines))
    if at < len(lines) and _depth(lines[:at]): at = 0
    new = [BEGIN] + (certs_block() if certs else []) + [l for i in items for l in block(i)] + [END]
    return '\n'.join(lines[:at] + new + lines[at:]) + '\n'


def _depth(lines):
    d = 0
    for l in lines:
        w = l.split(None, 1)[0].lower() if l.strip() else ''
        d += w in ('if', 'ifn'); d -= w == 'endif'
    return d


def reaches_install(get):
    """does the chain of start-up scripts get to 'install'? get(name) -> text or None"""
    todo, seen = ['rebornstarter'], set()
    while todo:
        n = todo.pop()
        if n in seen: continue
        if n == 'install': return True
        seen.add(n)
        for m in re.finditer(r'(?im)^\s*cmd\s+"?z:\\private\\101f80be\\sc\\([\w.-]+)', get(n) or ''): todo.append(m.group(1).lower())
    return False


def place(items, free):
    """free: [(layer id, bytes)] top layer first. -> {item id: layer id or None}. Everything in the top layer if it fits
    (then only that file has to be flashed), else the biggest ones go to the layer with the most room."""
    rom = sorted((i for i in items if i['where'] == 'rom'), key=lambda i: -i['size'])
    if not free: return {i['id']: None for i in rom}
    if sum(i['size'] + 64 for i in rom) <= free[0][1]: return {i['id']: free[0][0] for i in rom}
    left = dict(free); out = {}
    for i in rom:
        order = sorted(left, key=lambda l: -left[l])
        l = next((l for l in order if left[l] >= i['size'] + 64), None)
        out[i['id']] = l
        if l: left[l] -= i['size'] + 64
    return out
