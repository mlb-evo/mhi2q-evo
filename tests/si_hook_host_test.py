"""Pinned SI ELF transformation; no firmware process execution or HU transport."""
import hashlib
from pathlib import Path
import struct
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
from prepare_si_hook_host import prepare, SI_SHA


class HostTest(unittest.TestCase):
    def test_only_literal_permission_byte_changes(self):
        original = (ROOT / 'local_logs/wireless-mediaconnector/files/eso/bin/apps/smartphone_integrator').read_bytes()
        self.assertEqual(hashlib.sha256(original).hexdigest(), SI_SHA)
        host = prepare(original)
        # Independent literal vector from the pinned ELF's third PT_LOAD header.
        self.assertEqual([i for i, (a, b) in enumerate(zip(original, host)) if a != b], [0xac])
        self.assertEqual((original[0xac], host[0xac]), (5, 7))
        self.assertEqual(len(host), len(original))
        self.assertEqual(host[0x100:], original[0x100:])
        self.assertEqual(struct.unpack_from('<I', host, 24), struct.unpack_from('<I', original, 24))
        broken = bytearray(original)
        broken[0x13e7a0 - 0x100000] ^= 1
        with self.assertRaisesRegex(ValueError, 'Unsupported stock SI hash'):
            prepare(bytes(broken))


if __name__ == '__main__':
    unittest.main()
