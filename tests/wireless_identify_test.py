import importlib.util
from pathlib import Path
import struct
import unittest

spec = importlib.util.spec_from_file_location('identify', Path(__file__).resolve().parents[1] / 'scripts/analyze_wireless_identify.py')
m = importlib.util.module_from_spec(spec)
spec.loader.exec_module(m)


def tlv(tag, value):
    return struct.pack('>HH', len(value) + 4, tag) + value


def frame(body):
    return b'@@' + struct.pack('>HH', len(body) + 6, 0x1d01) + body


def log():
    before = frame(tlv(0, b'PRIVATE_NAME\0') + tlv(6, b'\x50\x00') + tlv(16, tlv(2, b'')))
    after = frame(before[6:] + tlv(30, tlv(0, b'\x00\x10')))
    lines = []
    for event, (stage, data) in enumerate(zip(m.STAGES, [before, after, after]), 1):
        prefix = f'[APDIAG] pid=42 event={event} dropped=0 {stage} session=0 '
        lines.append(prefix + f'offset=0 count={len(data)} hex={data.hex()}')
        lines.append(prefix + f'end captured={len(data)} total={len(data)} truncated=0')
    return '\n'.join(lines)


class IdentifyTest(unittest.TestCase):
    def test_exact_append_and_no_private_strings(self):
        result = m.analyze(log())
        self.assertTrue(result['original_tlvs_preserved_as_prefix'])
        self.assertTrue(result['after_equals_transport'])
        self.assertEqual(result['appended_ids'], ['0x001e'])
        self.assertNotIn('PRIVATE_NAME', str(result))

    def test_incomplete_dump_rejected(self):
        with self.assertRaises(ValueError):
            m.analyze(log().replace('truncated=0', 'truncated=1', 1))

    def test_offset_gap_rejected(self):
        with self.assertRaises(ValueError):
            m.analyze(log().replace('offset=0', 'offset=1', 1))

    def test_bad_tlv_length_rejected(self):
        with self.assertRaises(ValueError):
            m.tlvs(b'\x00\x09\x00\x01\x00')


if __name__ == '__main__':
    unittest.main()
