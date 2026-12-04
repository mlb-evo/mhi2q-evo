"""Literal vehicle metadata vectors, without altering the shipping profile."""
import unittest

from tools.wireless.identity import vehicle_components


class VehicleIdentityTest(unittest.TestCase):
    def test_diesel_vector(self):
        expected = bytes.fromhex(
            '00240014 00060000 0f20 000c0001 56656869636c6500 '
            '00050002 01 00090006 4175646900 '
            '00280015 00060000 0f21 00120001 56656869636c6553746174757300 '
            '00040003 00040004 00040006')
        self.assertEqual(vehicle_components(1, 7), expected)

    def test_no_unverified_engine_or_fields(self):
        for engine, fields in ((4, 7), (-1, 7), (None, 7), (1, 0), (1, 8)):
            with self.assertRaises(ValueError):
                vehicle_components(engine, fields)

    def test_no_warning_without_admission(self):
        expected = bytes.fromhex(
            '00240014 00060000 0f20 000c0001 56656869636c6500 '
            '00050002 01 00090006 4175646900 '
            '00240015 00060000 0f21 00120001 56656869636c6553746174757300 '
            '00040003 00040004')
        self.assertEqual(vehicle_components(1, 3), expected)


if __name__ == '__main__':
    unittest.main()
