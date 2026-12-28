"""Offline editor integration check using a disposable project."""
from pathlib import Path
from unittest.mock import patch
import tempfile
import shutil
import unittest

import server
import e7hid


class Request:
    def __init__(self, value):
        self.value = value

    def body_json(self):
        return {'disabled': self.value}

    def send_json(self, result):
        self.result = result


class ToggleTest(unittest.TestCase):
    def test_roundtrip(self):
        source = Path(server.WS)/'reborn-mod-12-09'
        if not source.exists():
            self.skipTest('E7 workspace unavailable')
        with tempfile.TemporaryDirectory() as temp, patch.object(server, 'WS', temp):
            shutil.copytree(source, Path(temp)/'test', ignore=shutil.ignore_patterns('out', 'orig_unpacked'))
            proj = server.Project('test')
            part = proj.part('rofs1')
            catalog = Path(part.disk(e7hid.REL))
            server.ecom_set(proj, 'hid', False)
            server.ecom_set(proj, 'mms', False)
            original = catalog.read_bytes()
            self.assertEqual(server.ecom_state(proj), set())
            before = server.part_changes(part)[1]     # the project's other edits
            for value in (True, True, False):
                req = Request(value)
                server.api_e7_hid(req, {}, 'test')
                self.assertEqual(req.result, {'disabled': value})
                self.assertIs(server.hid_state(proj), value)
                self.assertEqual(catalog.read_bytes(), e7hid.trial_catalog(original) if value else original)
            self.assertEqual(server.part_changes(part)[1], before)
            # MMS push handler, alone and together with HID
            for hid, mms in ((False, True), (True, True), (True, False), (False, False)):
                server.ecom_set(proj, 'hid', hid)
                server.ecom_set(proj, 'mms', mms)
                want = {k for k, v in (('hid', hid), ('mms', mms)) if v}
                self.assertEqual(server.ecom_state(proj), want)
                self.assertEqual(catalog.read_bytes(), e7hid.catalog(original, want) if want else original)
            self.assertEqual(server.part_changes(part)[1], before)
            # our own Settings plugin survives the other choices and leaves nothing behind
            server.ecom_add(proj, b'x' * 30)
            server.ecom_set(proj, 'hid', True)
            self.assertEqual(server.ecom_added(part), b'x' * 30)
            self.assertEqual(server.ecom_state(proj), {'hid'})
            server.ecom_set(proj, 'hid', False)
            server.ecom_add(proj, None)
            self.assertEqual(catalog.read_bytes(), original)
            catalog.write_bytes(b'unknown')
            with self.assertRaises(server.HTTPError):
                server.api_e7_hid(Request(True), {}, 'test')
            self.assertEqual(catalog.read_bytes(), b'unknown')


if __name__ == '__main__':
    unittest.main()
