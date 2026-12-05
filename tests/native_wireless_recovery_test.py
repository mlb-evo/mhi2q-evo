"""Stock SI/BT extraction from the firmware app.img; no HU transport."""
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


def digest(data):
    return hashlib.sha256(data).hexdigest()


class RecoveryTest(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.output = self.root / 'build/native-wireless-recovery'
        self.image = {'eso/bin/apps/btstack': b'factory btstack',
                      'eso/bin/apps/smartphone_integrator': b'factory SI'}
        self.missing = False
        case = self

        class Image:
            def __init__(self, path):
                self.file = self

            def walk(self):
                paths = list(case.image)
                return [(path, path) for path in (paths[1:] if case.missing else paths)]

            def data(self, inode):
                return case.image[inode]

            def close(self):
                pass

        patches = patch.multiple(
            recovery, ROOT=self.root, Image=Image,
            FACTORY_APP_SOURCES={'eso/bin/apps/btstack': digest(b'factory btstack'),
                                 'eso/bin/apps/smartphone_integrator': digest(b'factory SI')})
        patches.start()
        self.addCleanup(patches.stop)

    def test_complete_factory_originals(self):
        recovery.prepare(self.output)
        manifest = recovery.verify(self.output)
        self.assertTrue(manifest['factory_stock'])
        self.assertEqual(manifest['targets'], {
            '/mnt/app/eso/bin/apps/btstack': 'btstack',
            '/mnt/app/eso/bin/apps/smartphone_integrator': 'smartphone_integrator'})
        self.assertEqual((self.output / 'btstack').read_bytes(), b'factory btstack')
        self.assertEqual(set(p.name for p in self.output.iterdir()), set(manifest['files']) | {'manifest.json'})
        self.assertFalse(any(p.name in ('reset_base.sh', 'cleanup-files.txt', 'file_verifier',
                                      'transaction-token', 'framework.json') for p in self.output.iterdir()))

    def test_wrong_or_missing_image_refused_before_output(self):
        self.image['eso/bin/apps/btstack'] = b'wrong firmware'
        with self.assertRaisesRegex(ValueError, 'Image recovery source changed'):
            recovery.prepare(self.output)
        self.assertFalse(self.output.exists())
        self.image['eso/bin/apps/btstack'] = b'factory btstack'
        self.missing = True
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
