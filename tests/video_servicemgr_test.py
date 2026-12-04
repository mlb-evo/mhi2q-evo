"""Dsistartup migration and firmware configuration transaction regressions."""
import json
import os
import time
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
sys.path.insert(0, str(Path(__file__).resolve().parents[1]/'scripts'))
import video_servicemgr as sm
ROOT = Path(__file__).resolve().parents[1]


class RegistrationTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.d = Path(self.temp.name)
        self.original = {
            'framework.json': {'procs': [{'name':'stock','id':100}]},
            'dsistartup.json': {'on_startup_normal':[{'cmd':'init','app':'stock'}],
                               'on_startup_download':[{'cmd':'keep'}], 'on_startup_lowpower':[]},
            'servicemgr_restart.json': {'broker':{'on_restart_failed':'reset'}}}
        for n, data in self.original.items():
            (self.d/n).write_text(json.dumps(data))

    def test_scope_and_idempotence(self):
        out = sm.patched_configs(self.d)
        dsi = json.loads(out['dsistartup.json'])
        self.assertEqual(dsi['on_startup_download'], self.original['dsistartup.json']['on_startup_download'])
        self.assertEqual(dsi['on_startup_lowpower'], [])
        self.assertEqual(set(out), {'dsistartup.json'})
        self.assertEqual(dsi['on_startup_normal'][-1], sm.load(sm.DIRECTORY/'startup.json'))
        self.assertNotIn('startup.sh', out)
        for n, data in out.items(): (self.d/n).write_bytes(data)
        self.assertEqual(sm.patched_configs(self.d), out)

    def test_collision(self):
        dsi = self.original['dsistartup.json']
        dsi['on_startup_normal'].append({'cmd': 'procstart', 'app': 'carplay_video_service', 'timeout': 7})
        (self.d/'dsistartup.json').write_text(json.dumps(dsi))
        with self.assertRaises(ValueError): sm.patched_configs(self.d)

    def test_complete_replacements_keep_bytes_and_reject_unrelated_changes(self):
        from unittest.mock import patch
        source = self.d/'deploy'
        source.mkdir()
        expected = sm.patched_configs(self.d)
        for name, data in expected.items():
            # ESO comments and local formatting must survive packaging exactly.
            expected[name] = b'# reviewed complete file\n'+data
            (source/name).write_bytes(expected[name])
        with patch.object(sm, 'REPLACEMENT_DIRECTORY', source):
            self.assertEqual(sm.replacement_configs(self.d), expected)
            dsi = sm.load(self.d/'dsistartup.json')
            dsi['unreviewed'] = True
            (self.d/'dsistartup.json').write_text(json.dumps(dsi))
            with self.assertRaisesRegex(ValueError, 'Target snapshot differs'):
                sm.replacement_configs(self.d)

    def test_wrong_startup_mode(self):
        dsi=self.original['dsistartup.json']
        dsi['on_startup_download'].append(sm.load(sm.DIRECTORY/'startup.json'))
        (self.d/'dsistartup.json').write_text(json.dumps(dsi))
        with self.assertRaises(ValueError): sm.patched_configs(self.d)

    def test_migrate_exact_legacy_registration(self):
        for name in ('carplay_video_service', 'carplay_video_supervisor'):
            dsi = json.loads(json.dumps(self.original['dsistartup.json']))
            command = {'cmd': 'procstart', 'app': name,
                       'timeout': 10000, 'blocking': False}
            dsi['on_startup_normal'].append(command)
            (self.d/'dsistartup.json').write_text(json.dumps(dsi))
            migrated = sm.patched_configs(self.d)
            (self.d/'dsistartup.json').write_bytes(migrated['dsistartup.json'])
            self.assertEqual(sm.patched_configs(self.d), migrated)
            command['timeout'] = 9
            (self.d/'dsistartup.json').write_text(json.dumps(dsi))
            with self.assertRaises(ValueError):
                sm.patched_configs(self.d)

    def test_marker_probe_and_installed_procstart_migrate_to_same_result(self):
        (self.d/'dsistartup.json').write_bytes((ROOT/'deploy/dsistartup.json.original').read_bytes())
        direct = sm.patched_configs(self.d)
        dsi = sm.load(self.d/'dsistartup.json')
        dsi['on_startup_normal'][-1] = sm.MARKER_STARTUP.copy()
        (self.d/'dsistartup.json').write_text(json.dumps(dsi))
        self.assertEqual(sm.patched_configs(self.d), direct)
        self.assertEqual(sm.replacement_configs(self.d),
                         {'dsistartup.json': (ROOT/'deploy/dsistartup.json').read_bytes()})


if __name__ == '__main__':
    unittest.main()
