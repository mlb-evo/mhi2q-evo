"""Prepare a reusable BT build without generating or importing pairing keys."""
from pathlib import Path
import json
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
import prepare_wireless_receiver as prepare


class PrepareTest(unittest.TestCase):
    def test_reused_build_removes_key_payload_and_overwrites_embedded_keys(self):
        with tempfile.TemporaryDirectory() as directory:
            folder = Path(directory)
            capture = folder / 'capture'
            capture.write_bytes(b'synthetic saved capture')
            output = folder / 'build'
            output.mkdir()
            old_keys = b'old persistent pairing secret'
            (output / 'identity.bin').write_bytes(old_keys)
            (output / 'bt_wireless_config.h').write_bytes(b'bw_identity_image=' + old_keys)
            stock = {'deviceID': '02:00:00:00:00:01'}
            with patch.object(prepare, 'stock_info', return_value=stock), patch.object(
                    prepare, 'info_bt_addresses', return_value=bytes.fromhex('020000000003')):
                prepare.prepare(capture, '10.173.189.1', output)
            self.assertFalse((output / 'identity.bin').exists())
            header = (output / 'bt_wireless_config.h').read_bytes()
            self.assertNotIn(b'bw_identity_image', header)
            for name in (b'bw_ssid', b'bw_password', b'bw_channel', b'bw_component'):
                self.assertNotIn(name, header)
            self.assertNotIn(old_keys, header)
            manifest = json.loads((output / 'config-manifest.json').read_text())
            self.assertEqual(manifest['wifi_credentials_source'], 'live_persistence_uap0_psk_verified')
            self.assertNotIn('identity_sha256', manifest)
            self.assertEqual(manifest['pairing_identity_source'], 'manager_persistent_store')


if __name__ == '__main__':
    unittest.main()
