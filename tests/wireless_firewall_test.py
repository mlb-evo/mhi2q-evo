"""Reviewed PF profiles carry exactly the WCP block generated from port definitions."""
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
import wireless_firewall as pf

STOCK = (b'wlan_if = "uap0"\nblock in quick on $wlan_if from <blacklist>\n' +
         pf.BLOCK + b'pass out quick on $wlan_if all keep state\n')


def configured(source=STOCK):
    return source.replace(pf.BLOCK, pf.rules() + pf.BLOCK)


class FirewallTest(unittest.TestCase):
    def test_scoped_wlan_and_wired_rules_literal_ports(self):
        added = pf.rules()
        self.assertTrue(added.startswith(pf.BEGIN) and added.endswith(pf.END))
        self.assertEqual(added.count(b'pass in quick'), 4)
        self.assertEqual(added.count(b'on carplay0 inet6'), 2)
        self.assertEqual(added.count(b'from fe80::/10 to fe80::/10'), 2)
        self.assertIn(b'port { 42104, 42112, 42113 }', added)
        self.assertIn(b'port { 42106, 42107, 42108, 42109, 42114, 42115, 42116, 42117, 42118, 42119, 42120, 42121, 42122, 42123 }', added)
        self.assertIn(b'port { 42100, 42101, 42102, 42104, 42105, 42112, 42113 }', added)
        self.assertIn(b'port { 42103, 42106, 42107, 42108, 42109, 42110, 42111, 42114, 42115, 42116, 42117, 42118, 42119, 42120, 42121, 42122, 42123 }', added)
        self.assertEqual(added.count(b'from ($wlan_if:network) to ($wlan_if)'), 2)

    def test_block_precedes_quick_block_once(self):
        self.assertEqual(pf.validate(configured()), configured())
        for bad in (STOCK, configured() + pf.rules(),
                    configured().replace(b'42104', b'42199', 1),
                    STOCK.replace(pf.BLOCK, pf.BLOCK + pf.rules()),
                    configured(STOCK + pf.BLOCK)):
            with self.subTest(bad=bad[-40:]), self.assertRaises(ValueError):
                pf.validate(bad)

    def test_reviewed_profiles_match_ports(self):
        pf.validate_profiles()
        self.assertFalse(list(pf.CONFIG_DIR.glob('*.original')))

    def test_profile_name_reported(self):
        with tempfile.TemporaryDirectory() as directory:
            folder = Path(directory)
            for name in pf.PROFILES:
                (folder / name).write_bytes(configured())
            pf.validate_profiles(folder)
            (folder / 'pf.ppp0.conf').write_bytes(STOCK)
            with self.assertRaisesRegex(ValueError, 'pf.ppp0.conf'):
                pf.validate_profiles(folder)


if __name__ == '__main__':
    unittest.main()
