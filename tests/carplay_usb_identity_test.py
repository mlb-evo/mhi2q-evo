#!/usr/bin/env python3
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools' / 'firmware'))
from carplay_usb_identity import default_address, matching_products


class UsbIdentityTest(unittest.TestCase):
    def test_independent_openssl_vector(self):
        expected = '7e39b5786cbd8c5a81c5f22d143b7443'
        self.assertEqual(default_address(0x05ac, 0x12a8, b'Test-Serial-A'), expected)
        self.assertEqual(matching_products(b'Test-Serial-A', expected), [0x12a8])
        self.assertNotEqual(default_address(0x05ac, 0x12a8, b'test-serial-a'), expected)

    def test_unverified_inputs_rejected(self):
        for serial in (b'', b'a\0b', b'\xff'):
            with self.assertRaises(ValueError):
                default_address(0x05ac, 0x12a8, serial)
        with self.assertRaises(ValueError):
            default_address(0x10000, 0, b'A')


if __name__ == '__main__':
    unittest.main()
