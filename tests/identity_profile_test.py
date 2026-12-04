"""Production capability template must not need a stock Identify capture."""
from pathlib import Path
import re
import sys
import unittest
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from tools.wireless import identity
from tools.wireless.identity import capability_profile, IAP2_ID_SOURCE_FIELDS
from scripts.analyze_wireless_identify import tlvs

class IdentityProfileTest(unittest.TestCase):
    def test_transport_tag_literals(self):
        # P5092 USB capture and reference builder: independent protocol values.
        self.assertEqual(identity.IAP2_ID_SERIAL_COMPONENT, 0x000e)
        self.assertEqual(identity.IAP2_ID_USB_DEVICE, 0x000f)
        self.assertEqual(identity.IAP2_ID_USB_HOST, 0x0010)

    def test_mirrored_field_constants(self):
        header = (Path(__file__).resolve().parents[1] / 'src/common/iap2/iap2_identity.h').read_text()
        fields = re.findall(r'(IAP2_ID_[A-Z_]+)\s*=\s*(\d+)', header)
        self.assertTrue(fields)
        for name, value in fields:
            self.assertEqual(getattr(identity, name), int(value), name)

    def test_mirrored_component_constants(self):
        header = (Path(__file__).resolve().parents[1] / 'src/common/iap2/iap2_identity.h').read_text()
        fields = re.findall(
            r'(IAP2_(?:EA|LOCATION|VEHICLE_INFORMATION|VEHICLE_STATUS)_[A-Z_]+)'
            r'\s*=\s*(0x[0-9a-f]+|\d+)', header)
        self.assertEqual(len(fields), 21)
        for name, value in fields:
            self.assertEqual(getattr(identity, name), int(value, 0), name)

    def test_wire_profile(self):
        profile = capability_profile()
        self.assertEqual(profile, bytes.fromhex(
            '4040019f1d0100360006'
            '50005002ae00ae024154415641574159fffb4c004c024c034c0552005203415b415c415d415f416041704172ea03'
            '43015703'
            '002e0007'
            '4e094e0a4e0c5001ae0141554158fffafffc4c014c045201520252044171ea00ea01'
            '43004e0d4e0e5702'
            '0005000800000600090000'
            '0021000a000500000100130001636f6d2e617564692e65786c61700000050002000029000a0005000002001b0001636f6d2e617564692e636172706c61792e65786c61700000050002000027000a000500000300190001636f6d2e766f6c6b73776167656e2e65786c61700000050002000036000a000500000400280001636f6d2e767761672e696e666f7461696e6d656e742e636172706c61792e65786c6170000005000200002d00160006000000010017000143696e656d6f475053436f6d706f6e656e7400000400110004001200040014'
            '0056001e00060000001000220001526f75746547756964616e6365446973706c6179436f6d706f6e656e74'
            '00000600020100000600030100000600040100000600050100000600060006000600070100000600080006'))
        fields = {tag for tag, _ in tlvs(profile[6:])}
        self.assertFalse(set(fields) & IAP2_ID_SOURCE_FIELDS)
        self.assertEqual(set(fields), {6, 7, 8, 9, 10, 22, 30})

    def test_mirrored_subscription_messages(self):
        header = (Path(__file__).resolve().parents[1] / 'src/common/iap2/iap2_messages.h').read_text()
        messages = dict(re.findall(r'(IAP2_MSG_[A-Z_]+)\s*=\s*(0x[0-9a-f]+)', header))
        names = [name for name in vars(identity)
                 if name.startswith('IAP2_MSG_') and name != 'IAP2_MSG_IDENTIFICATION_INFORMATION']
        self.assertEqual(len(names), 44)
        for name in names:
            self.assertEqual(getattr(identity, name), int(messages[name], 16), name)

if __name__ == '__main__': unittest.main()
