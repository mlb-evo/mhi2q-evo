"""Private Wi-Fi configuration used by the Bluetooth receiver path."""
from pathlib import Path
import sys
import unittest
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
from prepare_wifi_config import response

class ConfigTest(unittest.TestCase):
    def test_wire_format(self):
        self.assertEqual(response('AP', '12345678', 36), bytes.fromhex(
            '40400024570300070001415000000d000231323334353637380000050003020005000424'))

    def test_invalid_config(self):
        for args in [('', '12345678', 1), ('x'*33, '12345678', 1),
                     ('x', 'short', 1), ('x', '12345678', 0),
                     ('x', '12345678', 256), ('x\0', '12345678', 1)]:
            with self.assertRaises(ValueError):
                response(*args)

if __name__ == '__main__':
    unittest.main()
