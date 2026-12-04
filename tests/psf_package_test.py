#!/usr/bin/env python3
"""Package consistency regressions, including a partial final hash block."""
import hashlib
import json
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from tools.firmware.verify_p5092_psf_package import HASH_BLOCK_BYTES, verify


class PackageTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        (self.root / 'shared').mkdir()
        (self.root / 'package').mkdir()
        self.directory = self.root / 'package'
        self.data = self.root / 'shared' / 'Basic.psf'
        self.data.write_bytes(b'a' * HASH_BLOCK_BYTES + b'xyz')
        manifest = {'region': 'fixture', 'countries': 'fixture', 'release': {},
                    'PSF_Detailed_Version': 'fixture', 'file': [
                        {'name': 'Basic.psf', 'source': '../shared',
                         'filesize': self.data.stat().st_size,
                         'checksum': {'offset': HASH_BLOCK_BYTES, 'size': 3, 'value': '78797a'}}]}
        (self.directory / 'content.pkg').write_text(json.dumps(manifest))
        (self.directory / 'content.sig').write_text('[Header]\nSignedFile="fixture.pkg"\n')
        self.hashes()

    def hashes(self):
        records = []
        for name, destination in (('../shared/Basic.psf', 'Basic.psf'),
                                  ('content.pkg', 'content.pkg'), ('content.sig', 'content.sig')):
            data = (self.directory / name).read_bytes()
            lines = ['FileName = "' + name + '"', 'Destination = "' + destination + '"',
                     'FileSize = "' + str(len(data)) + '"']
            for i, offset in enumerate(range(0, len(data), HASH_BLOCK_BYTES)):
                digest = hashlib.sha1(data[offset:offset + HASH_BLOCK_BYTES]).hexdigest()
                lines.append('CheckSum' + (str(i) if i else '') + ' = "' + digest + '"')
            records.extend(lines + [''])
        (self.directory / 'hashes.txt').write_text('\n'.join(records))

    def test_shared_source_and_partial_block(self):
        result = verify(self.directory)
        self.assertEqual(result['sha1_blocks'], 4)
        self.assertEqual(result['manifest_regions_equal'], 1)
        self.assertFalse(result['signature_verified'])
        self.assertEqual(result['files'][0]['path'], str(self.data.resolve()))

    def test_corrupt_last_block(self):
        with self.data.open('r+b') as stream:
            stream.seek(-1, 2)
            stream.write(b'!')
        with self.assertRaisesRegex(ValueError, 'SHA-1 block mismatch'):
            verify(self.directory)

    def test_missing_block(self):
        hashes = self.directory / 'hashes.txt'
        hashes.write_text('\n'.join(line for line in hashes.read_text().splitlines()
                                    if not line.startswith('CheckSum1 ')))
        with self.assertRaisesRegex(ValueError, 'Missing or unexpected checksum'):
            verify(self.directory)

    def test_manifest_region_is_checked_independently(self):
        path = self.directory / 'content.pkg'
        manifest = json.loads(path.read_text())
        manifest['file'][0]['checksum']['value'] = '787900'
        path.write_text(json.dumps(manifest))
        self.hashes()
        with self.assertRaisesRegex(ValueError, 'Manifest checksum region mismatch'):
            verify(self.directory)

    def test_manifest_cannot_select_an_unhashed_source(self):
        path = self.directory / 'content.pkg'
        manifest = json.loads(path.read_text())
        manifest['file'][0]['source'] = '.'
        path.write_text(json.dumps(manifest))
        self.hashes()
        with self.assertRaisesRegex(ValueError, 'Manifest path/size mismatch'):
            verify(self.directory)

    def test_duplicate_file_is_rejected(self):
        path = self.directory / 'hashes.txt'
        path.write_text(path.read_text() + '\n' + path.read_text())
        with self.assertRaisesRegex(ValueError, 'Duplicate package file'):
            verify(self.directory)


if __name__ == '__main__':
    unittest.main()
