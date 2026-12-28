"""Preinstalled packages: start-up script lines, and a build on a disposable copy of the project."""
from pathlib import Path
from unittest.mock import patch
import io, hashlib, os, shutil, tempfile, unittest

import server  # first: it adds the tools folder to the path
import rofstool, preinstall

OUT = Path(__file__).resolve().parents[2]/'out'
P_INSTALL = preinstall.PHONE_MARK


def run(text, files, fails=(), log=None):
    """the phone's script engine as read from rebornstarter.exe: files = set of existing paths, changed in place"""
    lines = [l.strip() for l in text.replace('\r\n', '\n').split('\n')]
    lines = [l for l in lines if l and l[0] not in ';#[']
    err = 0; stack = []; log = [] if log is None else log
    for l in lines:
        w, _, a = l.partition(' ')
        live = all(stack)
        if w == 'if': stack.append((err != 0 if a == '-e' else a.lower() in files) if live else False)
        elif w == 'else':
            outer = all(stack[:-1]); stack[-1] = outer and not stack[-1]
        elif w == 'endif': stack.pop()
        elif live:
            if w == 'cp':
                s, d = a.split(' '); err = 0 if s.lower() in files else -1
                if not err: files.add(d.lower() + s.lower().split('\\')[-1])
            elif w == 'install':
                err = -5 if any(x in a for x in fails) else 0; log.append(a)
            elif w == 'rm': files.discard(a.lower())
            elif w == 'note': err = 0; log.append(l)
            else: raise AssertionError(l)
    assert not stack
    return log


def item(n, **k): return dict({'id': 'id%d' % n, 'name': 'App "%d"' % n, 'file': 'App_%d.sis' % n, 'drive': 'c', 'where': 'rom', 'size': 10}, **k)


class ScriptTest(unittest.TestCase):
    def setUp(self):
        self.items = [item(1), item(2, drive='e'), item(3, where='mass', drive='e')]
        self.rom = {'z:\\data\\shadow\\c\\' + m for i in self.items for m in preinstall.markers(i)}
        self.rom |= {preinstall.phone_path(i).lower() for i in self.items}
        self.text = preinstall.script('if c:\\x\r\nelse\r\n cp z:\\a c:\\\r\nendif', self.items)

    def test_once(self):
        files = set(self.rom)
        self.assertEqual(run(self.text, files), ['"z:\\data\\installs\\pre\\App_1.sis"', '-e "z:\\data\\installs\\pre\\App_2.sis"', '-e "e:\\preinstall\\App_3.sis"'])
        self.assertEqual(run(self.text, files), [])                     # not again at the next start

    def test_failure(self):
        files = set(self.rom); log = [run(self.text, files, ['App_2']) for _ in range(5)]
        self.assertEqual([len(x) for x in log], [3, 1, 2, 0, 0])        # 3 tries, then the notice, then silence
        self.assertEqual(log[2][1], 'note "App 2 could not be installed"')

    def test_missing_file_waits(self):
        p = 'e:\\preinstall\\app_3.sis'; files = self.rom - {p}
        self.assertEqual(len(run(self.text, files)), 2); self.assertEqual(run(self.text, files), [])
        files.add(p); self.assertEqual(len(run(self.text, files)), 1)

    def test_jump_at_end(self):
        t = preinstall.script('if c:\\x\n cp a b\nendif\ncmd z:\\y\n', self.items[:1]).strip().split('\n')
        self.assertEqual(t[-1], 'cmd z:\\y'); self.assertEqual(t[3], preinstall.BEGIN)

    def test_bad_files(self):
        for b in (b'', b'PK\3\4' * 20, bytes(100)):
            with self.assertRaises(preinstall.Bad): preinstall.read_sis(b)


class H:
    def __init__(self, body): self.b = body
    def body_len(self): return len(self.b)
    def stream_body_to(self, p): Path(p).write_bytes(self.b)
    def body_json(self): return self.b
    def send_json(self, o): self.out = o


def tree_md5(d):
    h = hashlib.md5()
    for f in sorted(p for p in Path(d).rglob('*') if p.is_file()): h.update(str(f.relative_to(d)).encode() + f.read_bytes())
    return h.hexdigest()


class BuildTest(unittest.TestCase):
    def up(self, f):
        h = H((OUT/f).read_bytes()); server.api_pre_upload(h, {'filename': f}, 'test'); return h.out

    def set(self, **k): h = H(k); server.api_pre_set(h, {}, 'test'); return h.out

    def test_build(self):
        source = Path(server.WS)/'reborn-mod-12-09'
        if not source.exists(): self.skipTest('E7 workspace unavailable')
        need = [OUT/(n + '.sis') for n in ('jot', 'torrent', 'sm64', 'stocks')] + [Path(server.pre_asset(s)) for s in preinstall.SWAPS]
        missing = [f.name for f in need if not f.exists()]
        if missing: self.skipTest('build or supply first (see assets/README.md): ' + ', '.join(missing))
        with tempfile.TemporaryDirectory(dir=server.WS, prefix='zz-') as temp, patch.object(server, 'WS', temp):
            shutil.copytree(source, Path(temp)/'test', ignore=shutil.ignore_patterns('out', 'preinstall'))
            proj = server.Project('test'); parts = Path(proj.d)/'parts'
            orig = tree_md5(parts)
            self.assertEqual(server.pre_state(proj)['items'], [])
            self.assertEqual(server.pre_overlay(proj, temp), ({}, None))
            # newer system files alone: ROFS1 only, except the certificate list, which needs a script line
            st = self.set(swap='tls13', on=True); self.assertEqual((st['parts'], st['swaps_fit']), (['rofs1'], True))
            self.set(swap='wlan', on=True); st = self.set(swap='certs', on=True); self.assertEqual(st['parts'], ['rofs1', 'rofs3'])
            for bad in ({'swap': 'nope', 'on': True}, {'swap': 'wlan', 'on': 1}):
                with self.assertRaises(server.HTTPError): self.set(**bad)
            r = self.up('jot.sis'); self.assertEqual(r['state']['items'][0]['place'], 'rofs3')  # small: ROFS3
            r = self.up('torrent.sis'); self.assertEqual(r['state']['parts'], ['rofs1', 'rofs3'])
            self.assertTrue(r['state']['dropped'])
            cut = H((OUT/'jot.sis').read_bytes()[:-500])
            with self.assertRaises(server.HTTPError): server.api_pre_upload(cut, {'filename': 'a.sis'}, 'test')
            r = self.up('sm64.sis'); self.assertEqual(r['item']['where'], 'mass')         # too big for the firmware
            self.set(id=r['item']['id'], where='rom')
            with self.assertRaises(server.HTTPError): server.build_project(proj, {})
            self.set(id=r['item']['id'], where='mass', drive='e')
            n = len(self.up('stocks.sis')['state']['items'])
            r = self.up('stocks.sis'); self.assertTrue(r['replaced']); self.assertEqual(len(r['state']['items']), n)
            res = server.build_project(proj, {}, '2031-02-03 04:05', 'Obsidian E7 (based on Reborn)')
            self.assertTrue(res['version'].endswith(' 2031-02-03 04:05'), res['version'])
            self.assertTrue(res['ok'], [c for p in res['parts'] for c in p['checks'] if not c['ok']])
            self.assertEqual(tree_md5(parts), orig)                                       # the workspace is untouched
            # read the finished images back
            found = {}
            for p in proj.meta['parts']:
                fp = Path(proj.out)/os.path.basename(p['fpsx'])
                if not fp.exists(): continue
                raw, hdr, its, lay = server.fpsx_layout(str(fp))
                base, buf = server.fpsxpack.flat(its, server.fpsxpack.find_rofs(its)[2])
                img = Path(temp)/(p['id'] + '.img'); a = lay['rofs_addr'] - base
                img.write_bytes(bytes(buf[a:a + lay['image_size']]))
                with server.contextlib.redirect_stdout(io.StringIO()): rofstool.unpack(str(img), str(Path(temp)/p['id']))
                m = server.jload(Path(temp)/p['id']/'manifest.json')
                for d in m['dirs']:
                    for f in d['files']:
                        if not f.get('hidden'): found[p['id'], d['path'] + f['name']] = (Path(temp)/p['id']/'files'/server.store_of(d, f)).read_bytes()
            for i in server.pre_state(proj)['items']:
                if i['where'] == 'mass': continue
                hit = [v for (l, k), v in found.items() if k.lower() == ('/data/installs/pre/' + i['file']).lower()]
                self.assertEqual(hit, [(OUT/i['filename']).read_bytes()], i['name'])
            for s in preinstall.SWAPS:
                hit = [v for (l, k), v in found.items() if k.lower() == s['path'].lower()]
                self.assertEqual([hashlib.md5(v).hexdigest() for v in hit], [s['md5']], s['id'])
            ver = [v for (l, k), v in found.items() if k.lower() == server.VERSION_TXT][0]
            self.assertEqual(ver.decode('utf-16'), 'Obsidian E7 (based on Reborn) \\n2031-02-03 04:05')
            sc = [v for (l, k), v in found.items() if l == 'rofs3' and k.lower() == preinstall.SCRIPT.lower()][0].decode('utf-16')
            self.assertEqual(sc.count('\n'), sc.count('\r\n'))
            z = {'z:' + k.lower().replace('/', '\\') for _, k in found} | {'e:\\preinstall\\' + i['file'].lower() for i in server.pre_items(proj)}
            pem = 'c:\\resource\\mbedtls\\cacerts\\cacert.pem'; z.add(pem)
            self.assertEqual(len(run(sc, z)), 4); self.assertEqual(run(sc, z), [])
            self.assertTrue({pem, 'c:\\system\\data\\' + preinstall.CERTS_MARK} <= z)
            for s in preinstall.SWAPS: self.set(swap=s['id'], on=False)
            for i in server.pre_items(proj): st = self.set(id=i['id'], remove=True)
            self.assertEqual((st['items'], st['parts'], st['dropped']), ([], [], []))
            self.assertEqual(os.listdir(Path(proj.d)/'preinstall'), ['packages.json'])


if __name__ == '__main__': unittest.main()
