"""Restyled lock-code screen for the RM-626 core (firmware/lockscreen in the nokia-e7 repo).

ROFS1 changes when on:
  /sys/bin/SecUi.dll      stock Belle Refresh 111.040.1511 file, patched to call secuistyle.dll
                          (PIN, PUK, code at boot and device lock: patch_secui.py)
  /sys/bin/SCPClient.dll  stock file of the same core, patched the same way (the lock code
                          that Settings asks: patch_scpclient.py)
  /sys/bin/secuistyle.dll the screen itself (built by firmware/lockscreen/build.sh)
  /sys/bin/autolock.exe   only with "keylock" on: patched so that locking the keys also locks the
                          phone (patch_autolock.py); stock otherwise
  only with "wipe" on (duress PIN, wrong code limit, remote wipe):
  /Private/10202BE9/E1A570C8.txt   their empty settings
  /sys/bin/RLock.exe      stock remote phone locking, patched to look for the remote wipe message too
  /sys/bin/gssimsecplugin.dll      Settings > Phone and SIM card, patched to show the three rows
  /resource/secuistyle.rsc         the dialogs of those rows
  /sys/bin/duresswipe.exe          asks for the phone's own deep reset; does nothing without wipe=real
  /resource/apps/musuitoolbaricons.mif  taken out to make room, if the project's ROFS3 hides it anyway
All byte-pair compressed like the rest of ROFS1. Off puts the stock files back.

secuistyle.dll is compiled in the repo's nokia-qt image (the Symbian toolchain). When the
editor can reach the Docker socket (docker-compose.yml mounts it), it starts that image itself
whenever firmware/lockscreen is newer than the DLL. Without the socket: run `make secuistyle`.
"""
import hashlib
import http.client
import importlib.util
import json
import os
import socket

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.join(HERE, '..', '..')
SRC = os.environ.get('SECUISTYLE_SRC', os.path.join(REPO, 'firmware', 'lockscreen'))
BUILD = os.environ.get('SECUISTYLE_BUILD', os.path.join(REPO, 'build', 'secuistyle'))
DLL_BUILT = os.path.join(BUILD, 'secuistyle.dll')
WIPE_BUILT = os.path.join(BUILD, 'duresswipe.exe')
RSC_BUILT = os.path.join(BUILD, 'secuistyle.rsc')
ALL_BUILT = (DLL_BUILT, WIPE_BUILT, RSC_BUILT)

SECUI = '/sys/bin/SecUi.dll'
SCP = '/sys/bin/SCPClient.dll'
AUTOLOCK = '/sys/bin/autolock.exe'
DLL = '/sys/bin/secuistyle.dll'
INI = '/resource/secuistyle.ini'                  # read by secuistyle.dll: clock=<style>
CLOCKS = {'sans': 'Nokia Sans (system font)', 'title': 'Nokia Sans Title SemiBold',
          'digi': 'Series 60 ZDigi (seven-segment)', 'off': 'No clock or date'}


# Duress PIN, wrong code limit, remote wipe. The settings themselves are chosen on the phone and live in
# this repository; the file only holds the empty defaults. "dry" never erases anything. "real" starts
# duresswipe.exe: the same reset as *#7370#, which formats E: and clears C: and then boots as new.
WIPES = {'off': 'Off', 'dry': 'Dry run (only shows what it would do)', 'real': 'Erase for real'}
WIPE_CENREP = '/Private/10202BE9/E1A570C8.txt'
WIPE_EXE = '/sys/bin/duresswipe.exe'
WIPE_RSC = '/resource/secuistyle.rsc'
OLD_GSPLUGIN = '/sys/bin/duressgsplugin.dll'     # the rows of an earlier version, with an ECom record
SPARE = '/resource/Apps/musuitoolbaricons.mif'   # 23 KB that nothing reads when ROFS3 hides it
WIPE_INFO = ('Adds three rows to the Phone and SIM card page of Settings, under "Remote phone locking": "Duress PIN", "Wrong '
             'code limit" (3 to 20 wrong codes in a row) and "Remote wipe" (an SMS with your secret text, 8 to 20 '
             'characters). Each asks your lock code first. Without "Erase for real" it is a DRY RUN: a trigger only shows a '
             'notice. PIN and text are chosen on the phone, stored there as salted hashes, and never part of the firmware file.')
ERASE_INFO = ('A trigger starts the phone\'s own factory reset at once, without a question: the same as *#7370#. It formats the '
              'mass memory E: and clears C: (apps, messages, contacts, settings), then the phone starts as new. '
              'This cannot be undone.')


def wipe_cenrep():
    acc = ' 0 cap_rd=ReadDeviceData cap_wr=WriteDeviceData'
    lines = ['cenrep', 'version 1', '[owner]', '0xE1A570C8', '[defaultmeta]', ' 0', '[platsec]',
             ' cap_rd=ReadDeviceData cap_wr=WriteDeviceData', '[Main]',
             '0x1 string8 ""' + acc,      # duress PIN hash, empty = none
             '0x2 string8 ""' + acc,      # its salt
             '0x3 int 0' + acc,           # wrong codes that trigger, 0 = off
             '0x4 int 0' + acc,           # wrong codes so far
             '0x5 string ""' + acc,       # the last dry run
             '0x6 string8 ""' + acc,      # remote wipe message hash, empty = off
             '0x7 string8 ""' + acc]      # its salt
    return b'\xff\xfe' + ('\r\n'.join(lines) + '\r\n').encode('utf-16-le')


def ini_bytes(clock, keylock=False, wipe='off'):
    return ('clock=%s\r\nkeylock=%d\r\nwipe=%s\r\n' % (clock, 1 if keylock else 0, wipe)).encode('ascii')


def ini_wipe(data):
    for line in data.decode('ascii', 'replace').splitlines():
        k, _, v = line.partition('=')
        if k.strip() == 'wipe' and v.strip() in WIPES:
            return v.strip()
    return 'off'


def ini_clock(data):
    for line in data.decode('ascii', 'replace').splitlines():
        k, _, v = line.partition('=')
        if k.strip() == 'clock' and v.strip() in CLOCKS:
            return v.strip()
    return 'sans'
STOCK_MD5 = '8ead96e3130142a843051ce4420624d2'     # SecUi.dll in the 111.040.1511 core
SCP_STOCK_MD5 = 'cf5a03c3a4df9b23a4bdd25280ab4d27' # SCPClient.dll in the same core
AUTOLOCK_STOCK_MD5 = 'ebf924d6fce5953980d8d66c241a0e75'  # autolock.exe in the same core
RLOCK = '/sys/bin/RLock.exe'
SIMSEC = '/sys/bin/gssimsecplugin.dll'
STOCK = {SECUI: STOCK_MD5, SCP: SCP_STOCK_MD5,     # the files patched to call secuistyle.dll
         AUTOLOCK: AUTOLOCK_STOCK_MD5,             # (autolock.exe only with keylock on,
         RLOCK: '18e7cef15b8b32a639ee3524cc28e172', SIMSEC: '45241f0053cd4785887afaee70f9739c'}            # these two only with wipe on)
PATCHER = {SECUI: ('patch_secui', 'patch'), SCP: ('patch_scpclient', 'patch'), AUTOLOCK: ('patch_autolock', 'patch'),
           RLOCK: ('patch_wipe', 'patch_rlock'), SIMSEC: ('patch_wipe', 'patch_simsec')}
KEYLOCK_INFO = ('Stock Symbian only asks the lock code after the autolock period of inactivity, so '
                'unlocking right after locking the keys needs no code. With this on, locking the keys '
                '(lock switch, or the screen timeout locking them) locks the phone at once, the same '
                'as the end of the autolock period. Only while the autolock period is set; '
                '"Off" keeps the stock behaviour. Patches autolock.exe.')
INFO = ('Lock-code screen in the style of a phone unlock screen: your wallpaper, blurred, behind a clock '
        'and a number pad, no edit field or softkeys. Covers the code asked at boot on an encrypted '
        'phone, the device lock, PIN queries and the lock code asked in Settings (patches SecUi.dll '
        'and SCPClient.dll). Numeric codes only: an alphanumeric lock code keeps the stock dialog. '
        'Press ✓ (or Enter) after the code. '
        'Create E:\\secuistyle.off to get the stock dialog back without flashing.')

_mods = {}
_cache = {}


def _mod(name):
    if name not in _mods:
        spec = importlib.util.spec_from_file_location('secuistyle_' + name, os.path.join(SRC, name + '.py'))
        m = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(m)
        _mods[name] = m
    return _mods[name]


def md5(b): return hashlib.md5(b).hexdigest()


def available():
    """why the option cannot be offered, or None"""
    for f in ('patch_secui.py', 'patch_scpclient.py', 'patch_autolock.py', 'patch_wipe.py', 'e32bytepair.py'):
        if not os.path.isfile(os.path.join(SRC, f)):
            return 'firmware/lockscreen is not reachable from the editor (%s)' % SRC
    if not all(map(os.path.isfile, ALL_BUILT)) and not can_compile():
        return 'secuistyle.dll is not built yet: run "make secuistyle" in the repo'
    return None


# ------------------------------------------------------------------ compiling secuistyle.dll
SOCK = os.environ.get('DOCKER_SOCK', '/var/run/docker.sock')
IMAGE = os.environ.get('SECUISTYLE_IMAGE', 'nokia-qt')
SOURCES = ('secuistyle.cpp', 'secuistyle.rss', 'duresswipe.cpp', 'build.sh')


def can_compile(): return os.path.exists(SOCK)


def stale():
    """the DLL is missing or older than its sources"""
    if not all(map(os.path.isfile, ALL_BUILT)):
        return True
    built = min(map(os.path.getmtime, ALL_BUILT))
    return any(os.path.getmtime(os.path.join(SRC, f)) > built for f in SOURCES
               if os.path.isfile(os.path.join(SRC, f)))


class _Unix(http.client.HTTPConnection):
    def __init__(self, timeout):
        super().__init__('localhost', timeout=timeout)

    def connect(self):
        self.sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.sock.settimeout(self.timeout)
        self.sock.connect(SOCK)


def _api(method, path, body=None, timeout=30):
    c = _Unix(timeout)
    try:
        c.request(method, path, body=None if body is None else json.dumps(body),
                  headers={'Content-Type': 'application/json'})
        r = c.getresponse()
        return r.status, r.read()
    finally:
        c.close()


def _host_dirs():
    """host paths of the SRC and BUILD mounts, read from this container's own record"""
    st, b = _api('GET', '/containers/%s/json' % socket.gethostname())
    if st != 200:
        raise RuntimeError('cannot inspect the editor container (Docker answered %d)' % st)
    mounts = {m['Destination']: m['Source'] for m in json.loads(b)['Mounts']}
    try:
        return mounts[os.path.realpath(SRC)], mounts[os.path.realpath(BUILD)]
    except KeyError:
        raise RuntimeError('%s and %s must be bind mounts (see docker-compose.yml)' % (SRC, BUILD))


def _logs(raw):
    """Docker's multiplexed log stream -> text"""
    out, p = bytearray(), 0
    while p + 8 <= len(raw):
        n = int.from_bytes(raw[p + 4:p + 8], 'big')
        out += raw[p + 8:p + 8 + n]
        p += 8 + n
    return out.decode('utf-8', 'replace')


def compile_dll():
    """build secuistyle.dll in the nokia-qt image; returns the build log, raises on failure"""
    src, build = _host_dirs()
    st, b = _api('POST', '/containers/create', {
        'Image': IMAGE, 'Env': ['HOME=/tmp'],
        'Cmd': ['bash', '/work/firmware/lockscreen/build.sh', '/work/build/secuistyle'],
        'HostConfig': {'Binds': [src + ':/work/firmware/lockscreen:ro', build + ':/work/build/secuistyle']}})
    if st != 201:
        raise RuntimeError('cannot start %s: %s' % (IMAGE, b.decode('utf-8', 'replace').strip()))
    cid = json.loads(b)['Id']
    try:
        _api('POST', '/containers/%s/start' % cid)
        st, b = _api('POST', '/containers/%s/wait' % cid, timeout=600)
        code = json.loads(b).get('StatusCode', -1) if st == 200 else -1
        log = _logs(_api('GET', '/containers/%s/logs?stdout=1&stderr=1' % cid)[1])
    finally:
        _api('DELETE', '/containers/%s?force=1' % cid)
    if code != 0:
        raise RuntimeError('secuistyle.dll did not compile:\n' + log[-3000:])
    return log


def payload(stocks, decompress, keylock=False, wipe='off'):
    """{rom path: stock bytes (as in ROFS1)} for the files in STOCK -> {rom path: bytes} to put in ROFS1"""
    with open(DLL_BUILT, 'rb') as f:
        dll = f.read()
    with open(WIPE_BUILT, 'rb') as f:
        exe = f.read()
    with open(RSC_BUILT, 'rb') as f:
        rsc = f.read()
    wipe = wipe != 'off'
    skip = ((AUTOLOCK,) if not keylock else ()) + ((RLOCK, SIMSEC) if not wipe else ())
    key = tuple(md5(stocks[p]) for p in sorted(STOCK)) + (md5(dll), md5(exe), md5(rsc), skip)
    if key not in _cache:
        for p in sorted(STOCK):
            if md5(stocks[p]) != STOCK[p]:
                raise ValueError('%s is not the one from the 111.040.1511 core' % p.rsplit('/', 1)[1])
        bp = _mod('e32bytepair').compress
        patch = lambda p: getattr(_mod(PATCHER[p][0]), PATCHER[p][1])
        out = {p: stocks[p] if p in skip else bp(patch(p)(decompress(stocks[p]))) for p in STOCK}
        out[DLL] = bp(dll)
        if wipe: out.update({WIPE_EXE: bp(exe), WIPE_RSC: rsc})
        _cache.clear()
        _cache[key] = out
    return _cache[key]


def built_info():
    st = os.stat(DLL_BUILT)
    return {'size': st.st_size, 'mtime': int(st.st_mtime)}
