"""Tweaks tab check on a disposable copy of the project."""
from pathlib import Path
from unittest.mock import patch
import shutil, tempfile, unittest

import server, tweaks


class TweaksTest(unittest.TestCase):
    def test_roundtrip(self):
        source = Path(server.WS)/'reborn-mod-12-09'
        if not source.exists(): self.skipTest('E7 workspace unavailable')
        with tempfile.TemporaryDirectory() as temp, patch.object(server, 'WS', temp):
            shutil.copytree(source, Path(temp)/'test', ignore=shutil.ignore_patterns('out'))
            proj = server.Project('test'); part = proj.part('rofs3')
            state = lambda: {i['id']: i for i in server.tweaks_state(proj, part)['items']}
            st = state()
            self.assertEqual(set(st), set(tweaks.BY_ID))             # every listed setting exists in this firmware
            server.tweaks_apply(proj, part, {k: i['stock'] for k, i in st.items()})
            before = server.part_changes(part)[1]
            for which in ('safe', 'max', 'lo', 'hi'):
                server.tweaks_apply(proj, part, {k: i[which] for k, i in st.items()})
                sp = server.tweaks_state(proj, part)['space']; self.assertEqual(sp['status'], 'fits', sp)
                for k, i in state().items(): self.assertEqual(i['value'], i[which], (which, k))
            # only the edited numbers differ from the firmware's file
            server.tweaks_apply(proj, part, {k: i['stock'] for k, i in st.items()})
            self.assertEqual(server.part_changes(part)[1], before)
            server.tweaks_apply(proj, part, {'highlight': 20})
            lower = server.lower_parts_of(proj, part); p = tweaks.cenrep_path(tweaks.BY_ID['highlight'])
            a = server.lower_text(lower, p)['text'].split('\n'); b = server.top_text(part, part.man(), p)['text'].split('\n')
            self.assertEqual([(x, y) for x, y in zip(a, b) if x != y],
                             [(x, x.replace('int 50', 'int 20')) for x in a if x.startswith('0x5 ')])
            for bad in ({'highlight': 1}, {'highlight': '20'}, {'highlight': True}, {'highlight': 20.5}, {'nope': 1}, {'jpeg': None}):
                with self.assertRaises(server.HTTPError): server.tweaks_apply(proj, part, bad)


    def test_popups(self):
        source = Path(server.WS)/'reborn-mod-12-09'
        if not source.exists(): self.skipTest('E7 workspace unavailable')
        import itertools, sysaprestart as sy
        with tempfile.TemporaryDirectory() as temp, patch.object(server, 'WS', temp):
            shutil.copytree(source, Path(temp)/'test', ignore=shutil.ignore_patterns('out'))
            proj = server.Project('test'); part = proj.part('rofs3')
            state = lambda: {i['id']: i['hidden'] for i in server.tweaks_state(proj, part)['popups']}
            every = [p['id'] for p in tweaks.POPUPS] + list(sy.NOTES) + [p['id'] for p in tweaks.POPUP_BINS]
            self.assertEqual(sorted(state()), sorted(every))
            server.popups_apply(proj, part, {k: False for k in every})       # the project may have some ticked
            self.assertFalse(any(state().values()))
            before = server.part_changes(part)[1]; menu = server.restart_state(proj)['on']
            server.popups_apply(proj, part, {k: True for k in every}); self.assertTrue(all(state().values()))
            for on in (False, True):                                 # "Restart" and the pop-ups do not undo each other
                server.sysap_apply(proj, restart=on); self.assertTrue(all(state().values()))
                self.assertEqual(server.restart_state(proj)['on'], on)
            server.popups_apply(proj, part, {'sim': False, 'unplug': False})
            self.assertEqual([k for k, v in state().items() if not v], ['unplug', 'sim'])
            server.popups_apply(proj, part, {k: False for k in every}); self.assertFalse(any(state().values()))
            self.assertTrue(server.restart_state(proj)['on'])
            server.sysap_apply(proj, restart=menu); self.assertEqual(server.part_changes(part)[1], before)
            for bad in ({'nope': True}, {'sim': 1}):
                with self.assertRaises(server.HTTPError): server.popups_apply(proj, part, bad)
            # the other patched files: alone, next to a broken one, and byte for byte
            for p in tweaks.POPUP_BINS:
                r1 = proj.part('rofs1'); server.popups_apply(proj, part, {p['id']: True})
                self.assertEqual([k for k, v in state().items() if v], [p['id']])
                self.assertIn(p['id'], server.popups_off(proj, server.restart_state(proj)))
                a = server.e32decomp.decompress(server.popup_bin_stock(r1, p))[0]
                b = server.e32decomp.decompress(server.popup_bin_payload(r1, p))[0]
                ok = {p['codeoff'] + x - p['base'] + i for x, o, _ in p['patch'] for i in range(len(bytes.fromhex(o)))} | set(range(0x14, 0x18))
                self.assertEqual(len(a), len(b)); self.assertTrue({i for i in range(len(a)) if a[i] != b[i]} <= ok); self.assertNotEqual(a, b)
                m = r1.man(); server.op_put(r1, m, server.rom_parts(p['path']), lambda dst: Path(dst).write_bytes(b'x')); r1.save_man(m)
                self.assertIn('changed by something else', server.popup_bins_state(proj)[p['id']]['error'])
                with self.assertRaises(server.HTTPError): server.popup_bin_apply(proj, p, True)
            # only the listed bytes differ, for every mix
            raw = server.e32decomp.decompress(server.restart_stock(proj.part('rofs1')))[0]
            base = {r: sy.patch(raw, restart=r) for r in (False, True)}; self.assertEqual(base[False], raw)
            for r in (False, True):
                for n in range(len(sy.NOTES) + 1):
                    for c in itertools.combinations(sy.NOTES, n):
                        d = sy.patch(raw, restart=r, notes=c); self.assertEqual(sy.detect(d), (r, set(c)))
                        ok = {0x9c + a - sy.CB + i for k in c for a, o, _ in sy.NOTES[k][3] for i in range(len(bytes.fromhex(o)))}
                        self.assertTrue({i for i in range(len(d)) if d[i] != base[r][i]} <= ok)


if __name__ == '__main__': unittest.main()
