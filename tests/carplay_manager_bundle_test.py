"""Host-only manager artifact provenance tests. No head-unit transport."""
import hashlib
import importlib.util
import json
from pathlib import Path
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('cm_package', ROOT / 'scripts/package_carplay_manager.py')
package = importlib.util.module_from_spec(spec)
spec.loader.exec_module(package)


class BundleTest(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        self.artifacts = self.root / 'build/carplay-manager'
        self.artifacts.mkdir(parents=True)
        source = self.root / 'src/carplay_manager/carplay_manager.c'
        source.parent.mkdir(parents=True)
        source.write_text('synthetic compilation source\n')
        manifest = {'sources': {'src/carplay_manager/carplay_manager.c': package.digest(source)}}
        for name in package.EXECUTABLES:
            # Synthetic ARM ELF signature: packaging tests do not execute these artifacts.
            data = b'\x7fELF\x01\x01' + bytes(12) + b'\x28\x00' + name.encode()
            (self.artifacts / name).write_bytes(data)
            manifest[name] = hashlib.sha256(data).hexdigest()
        (self.artifacts / 'manifest.json').write_text(json.dumps(manifest))

    def test_changed_source_refused(self):
        (self.root / 'src/carplay_manager/carplay_manager.c').write_text('changed\n')
        with self.assertRaisesRegex(ValueError, 'Source changed'):
            package.validate_artifacts(self.root)

    def test_changed_binary_refused(self):
        (self.artifacts / 'identity_provider').write_bytes(b'changed')
        with self.assertRaisesRegex(ValueError, 'Executable hash'):
            package.validate_artifacts(self.root)

    def test_wrong_architecture_refused_even_with_matching_hash(self):
        path = self.artifacts / 'mfi_auth_helper'
        data = bytearray(path.read_bytes())
        data[18:20] = b'\x3e\x00'
        path.write_bytes(data)
        manifest_path = self.artifacts / 'manifest.json'
        manifest = json.loads(manifest_path.read_text())
        manifest[path.name] = package.digest(path)
        manifest_path.write_text(json.dumps(manifest))
        with self.assertRaisesRegex(ValueError, 'ARM32'):
            package.validate_artifacts(self.root)


if __name__ == '__main__':
    unittest.main()
