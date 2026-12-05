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
        factory = self.root / recovery.FACTORY_DIR
        factory.mkdir(parents=True)
        self.config = factory / 'smartphone_integrator.json'
        self.config.write_bytes(b'{"exec": "dio_manager"}\n')
        (factory / 'pf.conf').write_bytes(b'factory PF without SSH\n')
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
                                 'eso/bin/apps/smartphone_integrator': digest(b'factory SI')},
            FACTORY_CONFIG_SOURCES={'eso/production/smartphone_integrator.json': digest(self.config.read_bytes()),
                                    'pf.conf': digest(b'factory PF without SSH\n')})
        patches.start()
        self.addCleanup(patches.stop)

    def test_complete_factory_originals(self):
        recovery.prepare(self.output)
        manifest = recovery.verify(self.output)
        self.assertTrue(manifest['factory_stock'])
        self.assertEqual(manifest['targets'], {
            '/mnt/app/eso/bin/apps/btstack': 'btstack',
            '/mnt/app/eso/bin/apps/smartphone_integrator': 'smartphone_integrator',
            '/mnt/system/etc/eso/production/smartphone_integrator.json': 'smartphone_integrator.json',
            '/mnt/system/etc/pf.conf': 'pf.conf'})
        self.assertEqual((self.output / 'pf.conf').read_bytes(), b'factory PF without SSH\n')
        self.assertEqual((self.output / 'btstack').read_bytes(), b'factory btstack')
        self.assertEqual(set(p.name for p in self.output.iterdir()), set(manifest['files']) | {'manifest.json'})
        self.assertFalse(any(p.name in ('reset_base.sh', 'cleanup-files.txt', 'file_verifier',
                                      'transaction-token', 'framework.json') for p in self.output.iterdir()))

    def test_changed_reviewed_config_refused(self):
        self.config.write_bytes(b'changed configuration')
        with self.assertRaisesRegex(ValueError, 'Reviewed factory config differs'):
            recovery.prepare(self.output)
        self.assertFalse(self.output.exists())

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
        del manifest['targets']['/mnt/system/etc/pf.conf']
        path.write_text(json.dumps(manifest))
        with self.assertRaisesRegex(ValueError, 'target inventory differs'):
            recovery.verify(self.output)

class PinnedSourcesTest(unittest.TestCase):
    def test_pinned_sources_match_the_reviewed_repository_files(self):
        for path, expected in recovery.FACTORY_CONFIG_SOURCES.items():
            self.assertEqual(digest((ROOT / recovery.FACTORY_DIR / Path(path).name).read_bytes()), expected, path)
        # Factory and luka-dev PF differ only in the luka-dev additions (SSH, SDIS).
        for name in ('pf.conf', 'pf.ecm0.conf', 'pf.mlan0.conf', 'pf.ppp0.conf'):
            factory = (ROOT / recovery.FACTORY_DIR / name).read_text()
            self.assertNotIn('port 22', factory, name)
            self.assertIn('port 22', (ROOT / 'deploy/wireless/firewall' / (name + '.original')).read_text(), name)


if __name__ == '__main__':
    unittest.main()
