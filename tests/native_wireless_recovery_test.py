"""Offline native-SI recovery sources; no reset/cleanup or HU transport."""
import hashlib
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
import native_wireless_recovery as recovery


class RecoveryTest(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.output = self.root / 'build/native-wireless-recovery'
        app = b'complete image executable'
        config = b'{"complete": "reviewed image-base configuration"}\n'
        source = self.root / 'deploy/native_wireless/recovery'
        source.mkdir(parents=True)
        self.config = source / 'smartphone_integrator.json'
        self.config.write_bytes(config)
        pf = self.root / 'deploy/wireless/firewall'
        pf.mkdir(parents=True)
        for name in recovery.PFS:
            (pf / (name + '.original')).write_bytes(('full PF original ' + name).encode())
        self.image_data = app
        self.missing_image = False
        case = self

        class Image:
            def __init__(self, path):
                self.file = self

            def walk(self):
                return [] if case.missing_image else [('eso/bin/apps/btstack', 7)]

            def data(self, inode):
                assert inode == 7
                return case.image_data

            def close(self):
                pass

        patches = patch.multiple(recovery, ROOT=self.root, Image=Image,
                                 APP_SOURCES={'eso/bin/apps/btstack': hashlib.sha256(app).hexdigest()},
                                 CONFIG_SOURCES={'smartphone_integrator.json': hashlib.sha256(config).hexdigest()})
        patches.start()
        self.addCleanup(patches.stop)

    def test_complete_originals_and_canonical_pf_only(self):
        recovery.prepare(self.output)
        manifest = recovery.verify(self.output)
        self.assertEqual((self.output / 'btstack').read_bytes(), b'complete image executable')
        self.assertEqual((self.output / 'smartphone_integrator.json').read_bytes(), self.config.read_bytes())
        self.assertEqual(manifest['targets']['/mnt/app/eso/bin/apps/btstack'], 'btstack')
        self.assertEqual(len(manifest['targets']), 6)
        self.assertFalse(manifest['factory_stock'])
        self.assertEqual(set(p.name for p in self.output.iterdir()), set(manifest['files']) | {'manifest.json'})
        self.assertFalse(any(p.name in ('reset_base.sh', 'cleanup-files.txt', 'file_verifier',
                                      'transaction-token', 'framework.json') for p in self.output.iterdir()))

    def test_changed_reviewed_config_refused(self):
        self.config.write_bytes(b'changed configuration')
        with self.assertRaisesRegex(ValueError, 'Reviewed recovery config differs'):
            recovery.prepare(self.output)

    def test_wrong_or_missing_image_refused_before_output(self):
        self.image_data = b'wrong firmware'
        with self.assertRaisesRegex(ValueError, 'Image recovery source changed'):
            recovery.prepare(self.output)
        self.assertFalse(self.output.exists())
        self.missing_image = True
        with self.assertRaisesRegex(ValueError, 'Image recovery sources missing'):
            recovery.prepare(self.output)
        self.assertFalse(self.output.exists())

    def test_corrupt_payload_and_target_inventory_refused(self):
        recovery.prepare(self.output)
        original = (self.output / 'btstack').read_bytes()
        (self.output / 'btstack').write_bytes(b'corrupt')
        with self.assertRaisesRegex(ValueError, 'recovery file differs'):
            recovery.verify(self.output)
        (self.output / 'btstack').write_bytes(original)
        path = self.output / 'manifest.json'
        manifest = json.loads(path.read_text())
        del manifest['targets']['/mnt/app/eso/bin/apps/btstack']
        path.write_text(json.dumps(manifest))
        with self.assertRaisesRegex(ValueError, 'target inventory differs'):
            recovery.verify(self.output)


if __name__ == '__main__':
    unittest.main()
