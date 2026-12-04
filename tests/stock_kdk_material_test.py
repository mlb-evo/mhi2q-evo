"""Material section/rolling-codec checks without proprietary payload fixtures."""
from pathlib import Path
import struct
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from tools.firmware.inspect_p5092_kdk_material import decode_material, decode_payload


def block(tag, payload):
    return struct.pack('<II', tag, 8 + len(payload)) + payload


def material():
    # Independently calculated literal vectors: encoded u_a/NUL/NUL and
    # decoded 00/01/02/ff/00, including rolling-state wraparound.
    return (block(0, b'8.1.4\0\0\0') + block(6, bytes.fromhex('40 87 00 00')) +
            block(4, bytes.fromhex('fc a0 3e c1 c2')) +
            block(8, bytes.fromhex('89 8b 8e 70 8f')))


class KdkMaterialTest(unittest.TestCase):
    def test_literal_decoder_and_independent_section_state(self):
        self.assertEqual(decode_payload(bytes.fromhex('89 8b 8e 70 8f')), bytes.fromhex('00 01 02 ff 00'))
        self.assertEqual(decode_payload(bytes.fromhex('fc a0 3e c1 c2')), b'u_a\0\0')
        decoded = decode_material(material())
        self.assertEqual(decoded['version'], '8.1.4')
        self.assertEqual(decoded['binary_format'], 0x8740)
        self.assertEqual(decoded['uniforms'], ['u_a'])
        self.assertEqual(decoded['program_binary'], bytes.fromhex('00 01 02 ff 00'))
        self.assertEqual([s['offset'] for s in decoded['sections']], [0, 16, 28, 41])

    def test_truncation_and_lengths_include_header(self):
        for data in (material()[:-1], material() + b'x', struct.pack('<II', 0, 7), struct.pack('<II', 0, 9999)):
            with self.subTest(data=data[:8]), self.assertRaises(ValueError):
                decode_material(data)

    def test_unknown_duplicate_and_missing_sections_are_explicit(self):
        for data in (material() + block(9, b'x'), material() + block(0, b'8.1.4'), material()[:28]):
            with self.assertRaises(ValueError):
                decode_material(data)

    def test_bad_format_payload_is_rejected(self):
        data = material().replace(block(6, bytes.fromhex('40 87 00 00')), block(6, b'ab'))
        with self.assertRaisesRegex(ValueError, 'binary format'):
            decode_material(data)

    def test_last_uniform_uses_native_appended_terminator(self):
        # u_a without its final NUL is the first three literal encoded bytes.
        data = material().replace(block(4, bytes.fromhex('fc a0 3e c1 c2')), block(4, bytes.fromhex('fc a0 3e')))
        self.assertEqual(decode_material(data)['uniforms'], ['u_a'])
        self.assertEqual(decode_material(data)['uniform_payload'], b'u_a')


if __name__ == '__main__':
    unittest.main()
