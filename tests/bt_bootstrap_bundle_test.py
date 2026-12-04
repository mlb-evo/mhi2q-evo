"""Offline ownership/package mismatches and actual generated-image selection."""
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
import bt_bootstrap_bundle as bundle


class BundleTest(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory(prefix='bt-profile-')
        self.addCleanup(self.directory.cleanup)
        self.root = Path(self.directory.name)
        self.build = self.root / 'build/wireless-receiver'
        self.build.mkdir(parents=True)
        # Distinct complete synthetic payloads, no credentials/firmware required.
        for index, name in enumerate(bundle.HELPERS):
            (self.build / name).write_bytes(('complete-%d-%s' % (index, name)).encode())
        receiver = bytearray(64)
        receiver[:6] = b'\x7fELF\x01\x01'
        receiver[18:20] = b'\x28\x00'
        (self.build / 'wireless_receiver').write_bytes(bytes(receiver) + b'wireless-video-setup=1')
        (self.build / 'info-profile.json').write_text(json.dumps({'displays': [
            {'type': 110, 'widthPixels': 1024, 'heightPixels': 480}]}))
        hook = bundle.UNIFIED_MARKER + b''.join((self.build / name).read_bytes()
                                              for name in bundle.HELPERS)
        (self.build / 'libbt_wireless.so').write_bytes(hook)
        self.manifest = {'native_bt_bootstrap': bundle.UNIFIED_PROFILE}
        for name in ('libbt_wireless.so', *bundle.HELPERS):
            self.manifest[name] = self.digest(name)

    def digest(self, name):
        return hashlib.sha256((self.build / name).read_bytes()).hexdigest()

    def test_bootstrap_source_freshness_and_relative_paths(self):
        hashes = {}
        for name in bundle.BUILD_SOURCES:
            path = self.root / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(('source-fixture ' + name).encode())
            hashes[name] = hashlib.sha256(path.read_bytes()).hexdigest()
        manifest = {'bt_bootstrap_sources': hashes}
        bundle.validate_sources(self.root, manifest)
        with self.assertRaisesRegex(ValueError, 'hashes missing'):
            bundle.validate_sources(self.root, {})
        hashes['../outside'] = 'unused'
        with self.assertRaisesRegex(ValueError, 'Invalid BT build source path'):
            bundle.validate_sources(self.root, manifest)
        del hashes['../outside']
        (self.root / bundle.BUILD_SOURCES[0]).write_bytes(b'changed after compile')
        with self.assertRaisesRegex(ValueError, 'Source changed|source changed'):
            bundle.validate_sources(self.root, manifest)

    def test_complete_unified_helpers(self):
        bundle.validate_unified(self.build, self.manifest)
        (self.build / 'mfi_sap_helper').write_bytes(b'fresh-helper')
        with self.assertRaisesRegex(ValueError, 'artifact mismatch'):
            bundle.validate_unified(self.build, self.manifest)
        self.manifest['mfi_sap_helper'] = self.digest('mfi_sap_helper')
        with self.assertRaisesRegex(ValueError, 'helper absent'):
            bundle.validate_unified(self.build, self.manifest)

    def test_receiver_image_excluded_even_with_valid_hook_hash(self):
        hook = self.build / 'libbt_wireless.so'
        hook.write_bytes(hook.read_bytes() + (self.build / 'wireless_receiver').read_bytes())
        self.manifest[hook.name] = self.digest(hook.name)
        with self.assertRaisesRegex(ValueError, 'exclude the receiver'):
            bundle.validate_unified(self.build, self.manifest)

    def test_current_profile_rejects_retired_or_missing_ownership(self):
        for profile in ('cbt1-kernel-image-shadow-v1', None):
            manifest = dict(self.manifest, native_bt_bootstrap=profile)
            with self.subTest(profile=profile), self.assertRaisesRegex(ValueError, 'Unified BT bootstrap profile missing'):
                bundle.validate_unified(self.build, manifest)

    def test_actual_manifest_generator_selects_explicit_ownership_profile(self):
        script = (ROOT / 'scripts/build_wireless_bundle.sh').read_text()
        generator = script.split("python3 - <<'PY'\n")[2].split('\nPY\n', 1)[0]
        (self.root / 'scripts').symlink_to(ROOT / 'scripts', target_is_directory=True)
        (self.root / 'src').symlink_to(ROOT / 'src', target_is_directory=True)
        (self.root / 'tools').symlink_to(ROOT / 'tools', target_is_directory=True)
        (self.root / 'third_party').symlink_to(ROOT / 'third_party', target_is_directory=True)
        for name in ('bt_loader_launcher', 'btstack.hook-host', 'bt_wireless_config.h',
                     'OPUS-COPYING', 'FDK-AAC-NOTICE', 'WIFI-SHA1-NOTICE', 'pc.stock.cksum', 'uaputl.stock.cksum', 'fdk-aac-2.0.3-source.tar.gz'):
            (self.build / name).write_bytes(('fixture-' + name).encode())
        hook = self.build / 'libbt_wireless.so'
        subprocess.run([sys.executable, '-c', generator], cwd=self.root,
                       env=os.environ, check=True, capture_output=True)
        manifest = json.loads((self.build / 'bundle-manifest.json').read_bytes())
        self.assertEqual(manifest['native_bt_bootstrap'], bundle.UNIFIED_PROFILE)
        bundle.validate_unified(self.build, manifest)

    def test_component_wrapper_only_publishes_successful_unified_build(self):
        scripts = self.root / 'scripts'
        scripts.mkdir()
        wrapper = scripts / 'build_unified_manager_bootstrap.sh'
        wrapper.write_bytes((ROOT / 'scripts/build_unified_manager_bootstrap.sh').read_bytes())
        builder = scripts / 'build_wireless_bundle.sh'
        builder.write_text("""#!/bin/sh
set -eu
echo generated > build/wireless-receiver/bundle-manifest.json
[ "${TEST_FAIL:-0}" = 0 ]
""")
        original = self.build / 'bundle-manifest.json'
        original.write_bytes(b'ordinary-original')
        output = self.root / 'build/unified-manager-bootstrap'
        output.mkdir()
        (output / 'stale').write_bytes(b'stale')
        for failure in ('1', '0'):
            result = subprocess.run(['sh', str(wrapper)], cwd=self.root,
                                    env=dict(os.environ, TEST_FAIL=failure), capture_output=True)
            self.assertEqual(result.returncode == 0, failure == '0', result.stderr)
            self.assertEqual(original.read_bytes(), b'generated\n')
            self.assertEqual((output / 'stale').exists(), failure == '1')
            self.assertFalse(list((self.root / 'build').glob('unified-bootstrap-save.*')))
        self.assertEqual((output / 'bundle-manifest.json').read_bytes(), b'generated\n')

    def test_actual_image_generator_excludes_receiver_only_in_unified_mode(self):
        script = (ROOT / 'scripts/build_wireless_bundle.sh').read_text()
        generator = script.split("python3 - <<'PY'\n", 1)[1].split('\nPY\n', 1)[0]
        (self.root / 'scripts').symlink_to(ROOT / 'scripts', target_is_directory=True)
        subprocess.run([sys.executable, '-c', generator], cwd=self.root, check=True)
        generated = (self.build / 'bt_wireless_images.h').read_text()
        self.assertNotIn('#define BW_', generated)
        self.assertNotIn('bw_receiver_image[]', generated)
        for name in ('bw_audio_image', 'bw_sap_image', 'bw_auth_image',
                     'bw_identity_provider_image', 'bw_handoff_image', 'bw_handoff_config_image'):
            self.assertIn(name + '[]', generated)



if __name__ == '__main__':
    unittest.main()
