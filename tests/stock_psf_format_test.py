"""Literal PSF60 fixtures: release-independent admission and malformed input.

No proprietary map bytes, map hashes, deployment or head-unit access required.
"""
from pathlib import Path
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


class StockPsfFormatTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.directory = tempfile.TemporaryDirectory()
        cls.path = Path(cls.directory.name)
        source = cls.path / 'open.c'
        source.write_text('#include "src/maneuver_render/stock_psf.h"\n'
                          'int main(int argc, char **argv) {\n'
                          '    if (argc != 2) return 2;\n'
                          '    cr_stock_psf_t *p = cr_stock_psf_open(argv[1]);\n'
                          '    if (!p) return 3;\n'
                          '    cr_stock_psf_close(p);\n'
                          '    return 0;\n}\n')
        cls.binary = cls.path / 'open'
        subprocess.run(['cc', '-D_POSIX_C_SOURCE=200809L', '-std=c99',
                        '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined',
                        '-g', '-I', str(ROOT), str(source),
                        str(ROOT / 'src/maneuver_render/stock_psf.c'),
                        str(ROOT / 'third_party/lzma/LzmaDec.c'), '-lm',
                        '-o', str(cls.binary)], check=True)

    @classmethod
    def tearDownClass(cls):
        cls.directory.cleanup()

    def admit(self, data, expected):
        path = self.path / 'fixture.psf'
        path.write_bytes(data)
        self.assertEqual(subprocess.run([str(self.binary), str(path)]).returncode,
                         0 if expected else 3)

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


if __name__ == '__main__':
    unittest.main()
