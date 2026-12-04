"""Local full-config binding, source freshness and grouped recovery contracts."""
import hashlib
import json
from pathlib import Path
import shutil
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
import unified_manager_bundle as bundle
import package_native_wireless as package
import verify_native_wireless_readback as readback


class BundleTest(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory(prefix='unified-package-')
        self.addCleanup(self.directory.cleanup)
        self.root = Path(self.directory.name)
        self.configuration = self.root / 'deploy/unified_manager'
        self.configuration.parent.mkdir(parents=True)
        shutil.copytree(ROOT / 'deploy/unified_manager', self.configuration)
        self.executable = b'fixture ARM body ' + b' '.join(bundle.MANAGER_MARKERS)
        self.hook = b'fixture SI hook ' + (self.configuration / bundle.manager.CONFIG).read_bytes()

    def test_package_requires_baseline_before_reading_artifacts(self):
        with patch.object(Path, 'read_text', side_effect=AssertionError('artifact read before baseline validation')):
            with self.assertRaisesRegex(ValueError, 'baseline is required'):
                package.package(None)

    def test_complete_reviewed_config_binding(self):
        bundle.validate_binding(self.configuration, self.hook, self.executable)
        for raw in (b'legacy-hook', self.hook[:-1]):
            with self.assertRaisesRegex(ValueError, 'complete reviewed'):
                bundle.validate_binding(self.configuration, raw, self.executable)
        with self.assertRaisesRegex(ValueError, 'embedded wireless core'):
            bundle.validate_binding(self.configuration, self.hook, b'legacy-manager')
        config = self.configuration / bundle.manager.CONFIG
        reviewed = config.read_bytes()
        config.write_bytes(reviewed.replace(b'"exec": "carplay_manager"',
                                            b'"exec": "carplay_startup.sh"'))
        with self.assertRaisesRegex(ValueError, 'may only change'):
            bundle.validate_config(self.configuration)
        config.write_bytes(reviewed)
        config.write_bytes(config.read_bytes().replace(b'--si-session', b'--no-session'))
        with self.assertRaisesRegex(ValueError, 'may only change'):
            bundle.validate_config(self.configuration)

    def test_migration_capture_is_exact_and_preserves_current_config(self):
        capture = self.root / 'capture'
        capture.mkdir()
        pins = {'profile': 'p5092-usb-control-20261014', 'files': {}}
        for name in bundle.MANAGED:
            data = ((self.configuration / 'smartphone_integrator.json.usb-original').read_bytes()
                    if name == 'smartphone_integrator.json' else ('complete old ' + name).encode())
            (capture / ('migration.' + name)).write_bytes(data)
            pins['files'][name] = hashlib.sha256(data).hexdigest()
        (self.configuration / 'usb-migration.json').write_text(json.dumps(pins))
        sources = bundle.migration_sources(self.root, capture)
        self.assertEqual(sources['smartphone_integrator.json.original'],
                         self.configuration / 'smartphone_integrator.json.usb-original')
        self.assertEqual(sources['smartphone_integrator.json.stock'],
                         self.configuration / 'smartphone_integrator.json.original')
        self.assertTrue(all(name + '.original' in sources for name in bundle.MANAGED))
        (capture / 'migration.carplay_manager').write_bytes(b'unknown binary')
        with self.assertRaisesRegex(ValueError, 'reviewed bytes'):
            bundle.migration_sources(self.root, capture)
        (capture / 'migration.carplay_manager').unlink()
        (capture / 'migration.carplay_manager').symlink_to(capture / 'migration.identity_provider')
        with self.assertRaisesRegex(ValueError, 'Full migration capture required'):
            bundle.migration_sources(self.root, capture)

    def test_installer_profile_and_target_map(self):
        self.assertFalse(bundle.is_unified(self.root))
        (self.root / 'unified-manager.profile').write_bytes(bundle.PROFILE)
        self.assertTrue(bundle.is_unified(self.root))
        rows = {name: target for name, target, _ in bundle.rows()}
        self.assertEqual(rows['smartphone_integrator.json'],
                         '/mnt/system/etc/eso/production/smartphone_integrator.json')
        self.assertEqual(rows['carplay_manager'], '/mnt/app/root/hooks/carplay_manager')
        self.assertFalse(any('framework.json' in target or 'startup.sh' in target for target in rows.values()))
        (self.root / 'unified-manager.profile').write_bytes(b'unknown\n')
        with self.assertRaisesRegex(ValueError, 'retained unified profile'):
            bundle.is_unified(self.root)

    def test_sources_require_fresh_manager_and_captured_baseline(self):
        build = self.root / 'build/carplay-manager'
        build.mkdir(parents=True)
        source = self.root / 'src/example.c'
        source.parent.mkdir()
        source.write_bytes(b'current source fixture')
        arm = bytearray(64)
        arm[:6] = b'\x7fELF\x01\x01'
        arm[18:20] = b'\x28\x00'
        manifest = {'sources': {'src/example.c': hashlib.sha256(source.read_bytes()).hexdigest()}}
        for name in bundle.manager.EXECUTABLES:
            raw = bytes(arm) + self.executable if name == 'carplay_manager' else bytes(arm) + name.encode()
            (build / name).write_bytes(raw)
            manifest[name] = hashlib.sha256(raw).hexdigest()
        (build / 'manifest.json').write_text(json.dumps(manifest))
        with self.assertRaisesRegex(ValueError, 'captured manager baseline'):
            bundle.sources(self.root, None, self.hook)
        # Existing baseline validator has its own capture tests. Mock that boundary
        # here; actual source-hash/ELF/config binding checks remain active.
        originals = ['smartphone_integrator.stock', 'btstack.stock', 'framework.json.stock',
                     'smartphone_integrator.json.original', 'carplay_manager.absent']
        with patch.object(bundle, 'validate_baseline', return_value=originals):
            sources = bundle.sources(self.root, self.root / 'baseline', self.hook)
            self.assertEqual(sources['carplay_manager'], build / 'carplay_manager')
            self.assertEqual(sources['smartphone_integrator.json.original'],
                             self.configuration / 'smartphone_integrator.json.original')
            self.assertNotIn('btstack.stock', sources)
            source.write_bytes(b'changed after build')
            with self.assertRaisesRegex(ValueError, 'Source changed since compilation'):
                bundle.sources(self.root, self.root / 'baseline', self.hook)

    def test_readback_requires_full_bytes_and_unambiguous_absence(self):
        expected = self.root / 'bundle'
        output = self.root / 'readback'
        expected.mkdir()
        output.mkdir()
        for name in bundle.MANAGED:
            (expected / name).write_bytes(('replacement ' + name).encode())
            (output / ('readback.' + name)).write_bytes((expected / name).read_bytes())
            if name == 'smartphone_integrator.json':
                (expected / (name + '.original')).write_bytes(b'complete original config')
            else:
                (expected / (name + '.absent')).write_bytes(b'absent\n')
        bundle.verify_readback(output, 'install', expected, readback.sha)
        (output / 'readback.carplay_manager').write_bytes(b'truncated')
        with self.assertRaisesRegex(ValueError, 'full-file readback differs'):
            bundle.verify_readback(output, 'install', expected, readback.sha)
        for name in bundle.MANAGED:
            raw = output / ('readback.' + name)
            if name == 'smartphone_integrator.json':
                raw.write_bytes((expected / (name + '.original')).read_bytes())
            else:
                raw.unlink()
                (output / ('readback.' + name + '.absent')).write_bytes(b'absent\n')
        bundle.verify_readback(output, 'restore', expected, readback.sha)
        (output / 'readback.carplay_manager').symlink_to(output / 'missing')
        with self.assertRaisesRegex(ValueError, 'absence readback differs'):
            bundle.verify_readback(output, 'restore', expected, readback.sha)


if __name__ == '__main__':
    unittest.main()
