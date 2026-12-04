#!/usr/bin/env python3
"""Exercise capture locally; never contacts a head unit."""
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
import collect_wireless_binding as binding


class BindingCaptureTest(unittest.TestCase):
    def run_capture(self, root, usb=False):
        command = binding.capture_command(str(root), usb=usb)
        # Prove that the HU path needs no unavailable utilities, including printf.
        command = 'printf() { return 127; }; dirname() { return 127; }; ' \
                  'cmp() { return 127; }; cksum() { return 127; }; ' \
                  'mkdir() { return 127; }; set -eu\n' + command
        return subprocess.run(['/bin/sh', '-c', command], check=True,
                              stdout=subprocess.PIPE, stderr=subprocess.PIPE).stdout

    def test_only_phone_id_leaves_gate_files(self):
        with tempfile.TemporaryDirectory(prefix="binding fixture '") as name:
            root = Path(name)
            token = 'abcdef01' * 4
            gate = root / 'wcp-auth-123'
            gate.write_text(token + '\n')
            phone = root / (gate.name + '.phone')
            phone.write_text(token + '\n012345abcdef\n')
            before = {p.name: p.read_bytes() for p in root.iterdir()}
            raw = self.run_capture(root)
            self.assertEqual(raw, b'wireless_phone_id=012345abcdef\n')
            self.assertNotIn(token.encode(), raw)
            self.assertEqual(binding.parse_ids(raw), ['012345ABCDEF'])
            self.assertEqual(before, {p.name: p.read_bytes() for p in root.iterdir()})

    def test_rejects_stale_malformed_and_symlinked_records(self):
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            token = 'a' * 32
            (root / 'wcp-auth-1.phone').write_text(token + '\n012345abcdef\n')
            (root / 'wcp-auth-2').write_text('b' * 32 + '\n')
            (root / 'wcp-auth-2.phone').write_text(token + '\n012345abcdef\n')
            (root / 'wcp-auth-3').write_text(token + '\n')
            (root / 'wcp-auth-3.phone').write_text(token + '\nsecret-payload\n')
            (root / 'wcp-auth-4').write_text(token + '\n')
            (root / 'private').write_text(token + '\n012345abcdef\n')
            (root / 'wcp-auth-4.phone').symlink_to(root / 'private')
            self.assertEqual(self.run_capture(root), b'wireless_phone_id=unavailable\n')

    def test_multiple_peers_and_unexpected_output(self):
        self.assertEqual(binding.parse_ids(
            b'wireless_phone_id=012345abcdef\nwireless_phone_id=FFEEDDCCBBAA\n'),
            ['012345ABCDEF', 'FFEEDDCCBBAA'])
        with self.assertRaises(ValueError):
            binding.parse_ids(b'secret=must-not-print\n')

    def test_usb_opaque_bytes_and_token_checks(self):
        with tempfile.TemporaryDirectory() as name:
            root = Path(name)
            token = 'a' * 32
            gate = root / 'wcp-auth-1'
            gate.write_text(token + '\n')
            (root / (gate.name + '.phone')).write_text(token + '\n012345abcdef\n')
            usb = root / (gate.name + '.usb')
            usb.write_text(token + '\n412d6243303132\n')
            raw = self.run_capture(root, usb=True)
            self.assertEqual(binding.parse_usb(raw), [b'A-bC012'])
            self.assertNotIn(token.encode(), raw)
            for invalid in ('abc', 'zz', 'aa' * 256):
                usb.write_text(token + '\n' + invalid + '\n')
                self.assertEqual(self.run_capture(root, usb=True),
                                 b'wireless_usb_hex=unavailable\n')
            usb.write_text('b' * 32 + '\n4142\n')
            self.assertEqual(binding.parse_usb(self.run_capture(root, usb=True)), [])


if __name__ == '__main__':
    unittest.main()
