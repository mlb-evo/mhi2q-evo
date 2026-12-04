"""Literal PSF60 fixtures: release-independent admission and malformed input.

No proprietary map bytes, map hashes, deployment or head-unit access required.
"""
from pathlib import Path
import json
import struct
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]


def fixture(padding=0):
    # Independent literal wire vector; deliberately not generated from C enums.
    fields = [(1, 2, 9), (114, 2, 24), (115, 1, 2), (116, 1, 5),
              (117, 1, 9), (130, 2, 9), (131, 1, 2), (135, 1, 3),
              (136, 1, 2), (141, 1, 2), (142, 1, 2), (143, 1, 4),
              (144, 1, 4), (154, 1, 4), (155, 1, 3), (156, 1, 2)]
    metadata = b''.join(struct.pack('<HH', key, {1: 0x200, 2: 0x400}[width]) +
                        value.to_bytes(width, 'little') for key, width, value in fields)
    data_end = 312 + padding
    meta_at = data_end + 8
    signature = meta_at + len(metadata)
    data = bytearray(signature + 1)
    for at, value in ((2, 60), (6, 242), (10, data_end), (14, 8),
                      (0x35, signature), (0x4d, len(data)),
                      (0x7a, meta_at), (0x7e, len(metadata))):
        struct.pack_into('<I', data, at, value)
    struct.pack_into('<III', data, 242, 0, 0, 1)
    struct.pack_into('<iiii', data, 254, 0, 1, 1, 0)
    data[270:273] = (7 << 21).to_bytes(3, 'little')
    data[273] = 3
    struct.pack_into('<IHIH', data, 274, 286, 13, 299, 13)
    data[meta_at:signature] = metadata
    return data


def paged_fixture(rows=520, metadata_prefix=b''):
    base = fixture()
    meta_at, meta_size = struct.unpack_from('<II', base, 0x7a)
    metadata = metadata_prefix + base[meta_at:meta_at + meta_size]
    counts = [min(255, rows - at) for at in range(0, rows, 255)]
    pages = []
    cursor = 242
    for count in counts:
        pages.append(cursor)
        cursor += 12 + count * 32
    if len(pages) > 1:
        cursor += 4 + len(pages) * 20
    index_end = cursor
    data_end = index_end + 26
    meta_at = data_end + 8
    data = bytearray(meta_at + len(metadata) + 1)
    data[:242] = base[:242]
    for at, value in ((10, data_end), (0x35, len(data) - 1), (0x4d, len(data)),
                      (0x7a, meta_at), (0x7e, len(metadata))):
        struct.pack_into('<I', data, at, value)
    ordinal = 0
    for page, (start, count) in enumerate(zip(pages, counts)):
        struct.pack_into('<III', data, start,
                         pages[page + 1] if page + 1 < len(pages) else 0,
                         pages[page - 1] if page else 0, count)
        for item in range(count):
            at = start + 12 + item * 32
            struct.pack_into('<iiii', data, at, 0, 1, 1, 0)
            # Descending independent IDs exercise sorting across page boundaries.
            data[at + 16:at + 19] = ((7 << 21) + rows - 1 - ordinal).to_bytes(3, 'little')
            data[at + 19] = 3
            struct.pack_into('<IHIH', data, at + 20, index_end, 13, index_end + 13, 13)
            ordinal += 1
    if len(pages) > 1:
        at = pages[-1] + 12 + counts[-1] * 32
        struct.pack_into('<I', data, at, len(pages))
        for page, target in enumerate(pages):
            struct.pack_into('<iiiiI', data, at + 4 + page * 20, 0, 1, 1, 0, target)
    data[meta_at:meta_at + len(metadata)] = metadata
    return data


class StockPsfFormatTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.directory = tempfile.TemporaryDirectory()
        cls.path = Path(cls.directory.name)
        source = ROOT / 'tests/stock_psf_io_test.c'
        cls.binary = cls.path / 'open'
        subprocess.run(['cc', '-D_POSIX_C_SOURCE=200809L', '-std=c99',
                        '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
                        '-g', '-I', str(ROOT), str(source),
                        str(ROOT / 'third_party/lzma/LzmaDec.c'), '-lm',
                        '-o', str(cls.binary)], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.directory.cleanup()

    def admit(self, data, expected):
        path = self.path / 'fixture.psf'
        path.write_bytes(data)
        result = subprocess.run([str(self.binary), str(path)], capture_output=True, text=True)
        self.assertEqual(result.returncode, 0 if expected else 3, result.stderr)
        return json.loads(result.stdout) if expected else None

    def test_compatible_content_and_size_changes(self):
        for padding in (0, 37, 65536):
            with self.subTest(padding=padding):
                data = fixture(padding)
                self.admit(data, True)
                # No release/content fingerprint is an admission requirement.
                data[-1] ^= 0xff
                self.admit(data, True)

    def test_truncated_or_mismatched_size(self):
        data = fixture()
        for changed in (data[:100], data[:-1], data + b'\0'):
            self.admit(changed, False)

    def test_invalid_header_index_and_block_bounds(self):
        mutations = [(2, 61), (6, 241), (10, 1), (14, 0xffffffff),
                     (0x35, 0xffffffff), (0x7a, 0xffffffff),
                     (0x7e, 0xffffffff), (242, 242), (246, 1),
                     (250, 0), (250, 256), (274, 0xffffffff),
                     (280, 312), (274, 254)]
        for at, value in mutations:
            with self.subTest(offset=at, value=value):
                data = fixture()
                struct.pack_into('<I', data, at, value)
                self.admit(data, False)

    def test_incompatible_schema(self):
        for key, value in ((1, 6), (114, 23), (115, 1), (116, 4),
                           (117, 8), (135, 2), (136, 3)):
            with self.subTest(key=key):
                data = fixture()
                needle = struct.pack('<H', key)
                at = data.index(needle, 320)
                data[at + 4] = value
                self.admit(data, False)


    def test_bulk_pages_and_sorted_complete_index(self):
        result = self.admit(paged_fixture(), True)
        self.assertEqual((result['rows'], result['pages']), (520, 3))
        self.assertEqual((result['first'], result['last']), (7 << 21, (7 << 21) + 519))
        self.assertEqual(result['calls'], 10)
        self.assertLess(result['bytes'], 18000)

    def test_metadata_window_boundary_and_large_skipped_blob(self):
        # Literal array TLV, not copied from the implementation's constants.
        for size in (8164, 65535):
            prefix = struct.pack('<HHH', 999, 0x900, size) + bytes(size)
            result = self.admit(paged_fixture(1, prefix), True)
            self.assertEqual(result['calls'], 5)
            self.assertLess(result['bytes'], 17000)
        data = paged_fixture(1, struct.pack('<HHH', 999, 0x900, 65535))
        self.admit(data, False)  # Declared blob would run past metadata end.

    def test_every_short_read_refuses_the_complete_open(self):
        path = self.path / 'short.psf'
        path.write_bytes(paged_fixture())
        for call in range(1, 11):
            with self.subTest(read_call=call):
                result = subprocess.run([str(self.binary), str(path), str(call)],
                                        capture_output=True, text=True)
                self.assertEqual(result.returncode, 3, result.stderr)
                self.assertEqual(result.stdout, '')

    def test_every_failed_seek_refuses_the_complete_open(self):
        path = self.path / 'seek.psf'
        path.write_bytes(paged_fixture())
        for call in range(1, 11):
            with self.subTest(seek_call=call):
                result = subprocess.run([str(self.binary), str(path), '0', str(call)],
                                        capture_output=True, text=True)
                self.assertEqual(result.returncode, 3, result.stderr)
                self.assertEqual(result.stdout, '')

    def test_page_links_directory_and_late_row_validation(self):
        data = paged_fixture()
        second = 242 + 12 + 255 * 32
        last = second + 12 + 255 * 32
        directory = last + 12 + 10 * 32
        mutations = [(second, second), (second + 4, 0),
                     (directory, 2), (directory + 4 + 16, 0), (directory + 4, 1)]
        for at, value in mutations:
            changed = bytearray(data)
            struct.pack_into('<I', changed, at, value)
            self.admit(changed, False)
        for at in (242 + 12, second + 12, last + 12 + 9 * 32):
            changed = bytearray(data)
            changed[at + 19] = 0
            self.admit(changed, False)
        changed = bytearray(data)
        changed[last + 12 + 9 * 32 + 16:last + 12 + 9 * 32 + 19] = changed[270:273]
        self.admit(changed, False)  # Duplicate ID in the last record after sorting.


if __name__ == '__main__':
    unittest.main()
