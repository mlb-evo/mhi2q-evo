"""Compare captured C DNSServiceRegister TXT with independently decoded C /info."""
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
from wireless_info_profile import profile

TXT_BYTES = Path(sys.argv.pop(1)).read_bytes()


class DiscoveryProfileTest(unittest.TestCase):
    def test_exact_txt_and_info(self):
        items = []
        offset = 0
        while offset < len(TXT_BYTES):
            length = TXT_BYTES[offset]
            offset += 1
            self.assertGreater(length, 0)
            self.assertLessEqual(offset + length, len(TXT_BYTES))
            items.append(TXT_BYTES[offset:offset + length].decode('ascii'))
            offset += length
        self.assertEqual(items, [
            'deviceid=02:00:00:00:00:01', 'features=0x5653aee2,0x61',
            'flags=0x4', 'model=AUDI 7369', 'srcvers=950.7.1', 'protovers=1.1',
            'pi=01234567-identity',
            'pk=0000000000000000000000000000000000000000000000000000000000000000'])
        txt = dict(item.split('=', 1) for item in items)
        # plistlib decodes the actual C serializer, not a Python profile preset.
        info = profile(txt['deviceid'], '02:00:00:00:00:03')
        low, high = (int(word, 16) for word in txt['features'].split(','))
        self.assertEqual(low | (high << 32), 0x615653aee2)
        self.assertEqual(low | (high << 32), info['features'])
        self.assertEqual(txt['model'], info['model'])
        self.assertEqual(txt['srcvers'], info['sourceVersion'])
        self.assertEqual(int(txt['flags'], 16), info['statusFlags'])


if __name__ == '__main__':
    unittest.main()
