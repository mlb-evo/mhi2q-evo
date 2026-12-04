"""Host-only checks for untrusted paths, transfer integrity and incomplete captures."""
import importlib.util
import json
import os
from pathlib import Path
import struct
import subprocess
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('wireless_visit', ROOT / 'scripts/collect_wireless_visit.py')
mod = importlib.util.module_from_spec(spec)
spec.loader.exec_module(mod)


class CollectionTest(unittest.TestCase):
    def test_reuse_skips_inventory_and_firmware_but_collects_phases(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            previous = root / 'previous'
            previous.mkdir()
            (previous / 'inventory.log').write_text('mlan0: flags=1\nTOOL tcpdump /usr/sbin/tcpdump\n')
            modes = []
            def remote(survey, name, mode=None, **kwargs):
                modes.append(mode)
                (survey.out / name).write_text('QNX\n' if mode is None else '[exit 0]\n')
                return 0
            with mock.patch.object(mod, 'ROOT', root), \
                    mock.patch.object(mod.Survey, 'remote', remote), \
                    mock.patch.object(mod.Survey, 'fetch_firmware') as fetch, \
                    mock.patch('builtins.input', side_effect=['same setup', '', '']), \
                    mock.patch('sys.argv', ['collector', '--reuse', str(previous), '--phase', 'A-idle']):
                self.assertEqual(mod.main(), 0)
                fetch.assert_not_called()
            self.assertNotIn('inventory', modes)
            self.assertNotIn('manifest', modes)
            self.assertEqual(modes.count('snapshot'), 2)
            folder = next(p for p in (root / 'local_logs').iterdir() if p.is_dir())
            events = json.loads((folder / 'report.json').read_text())
            self.assertTrue(any(e.get('capture_enabled') for e in events))
            self.assertTrue((folder / 'inventory-reused.log').exists())

    def test_lost_ssh_stops_before_asking_for_phone_action(self):
        with tempfile.TemporaryDirectory() as tmp:
            survey = mod.Survey('mmi', Path(tmp))
            survey.remote = mock.Mock(return_value=255)
            with mock.patch('builtins.input') as prompt:
                with self.assertRaises(RuntimeError):
                    survey.phase('D-usb', 'Connect USB', True, ['carplay0'])
                prompt.assert_not_called()

    def test_one_visit_with_fake_ssh_and_verified_file(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            payload = root / 'fixture'
            payload.write_bytes(b'firmware fixture')
            crc, size = subprocess.check_output(['cksum', str(payload)], text=True).split()[:2]
            ssh = root / 'ssh'
            ssh.write_text('''#!/usr/bin/env python3
import sys
command = sys.argv[-1]
if command == 'uname -s':
    print('QNX')
elif 'manifest' in command:
    sys.stdin.read()
    print('%s %s /eso/lib/libairplay.so')
elif command.startswith('test -f '):
    sys.stdout.buffer.write(b'firmware fixture')
else:
    script = sys.stdin.read()
    assert 'QNX head unit required' in script
    print('mlan0: flags=1')
    print('[exit 0]')
''' % (crc, size))
            ssh.chmod(0o700)
            answers = ['iPhone / iOS / P5092', '', '', 's', 's', 's', 's']
            with mock.patch.object(mod, 'ROOT', root), \
                    mock.patch.dict(os.environ, {'PATH': str(root) + os.pathsep + os.environ['PATH']}), \
                    mock.patch('builtins.input', side_effect=answers), \
                    mock.patch('sys.argv', ['collector', 'mmi']):
                self.assertEqual(mod.main(), 0)
            folders = [p for p in (root / 'local_logs').iterdir() if p.is_dir()]
            self.assertEqual(len(folders), 1)
            folder = folders[0]
            self.assertEqual((folder / 'files/eso/lib/libairplay.so').read_bytes(), payload.read_bytes())
            self.assertTrue((folder / 'A-idle.log').exists())
            self.assertTrue((folder / 'final.log').exists())
            self.assertTrue(any(e.get('status') == 'verified transfer'
                                for e in json.loads((folder / 'report.json').read_text())))

    def test_manifest_rejects_traversal_and_shell_source(self):
        text = ('1 2 /eso/lib/libairplay.so\n1 2 /etc/../../dev/i2c8\n'
                '1 2 /etc/$(id)\n1 2 /dev/i2c8\n1 2 /etc/file;id\n')
        self.assertEqual(mod.parse_manifest(text), {'/eso/lib/libairplay.so': (1, 2)})

    def test_interface_discovery_deduplicates_and_excludes_loopback(self):
        self.assertEqual(mod.interfaces('lo0: flags=1\nmlan0: flags=2\ncarplay0: flags=3\nmlan0: flags=2\n'),
                         ['mlan0', 'carplay0'])

    def test_pcap_distinguishes_empty_valid_and_truncated(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / 'capture'
            header = struct.pack('<IHHIIII', 0xa1b2c3d4, 2, 4, 0, 0, 2048, 1)
            path.write_bytes(header)
            self.assertEqual(mod.pcap_packets(path), 0)
            packet = struct.pack('<IIII', 1, 0, 4, 4) + b'abcd'
            path.write_bytes(header + packet)
            self.assertEqual(mod.pcap_packets(path), 1)
            path.write_bytes(header + packet[:-1])
            self.assertEqual(mod.pcap_packets(path), -1)

    def test_timeout_is_retained_as_failure(self):
        with tempfile.TemporaryDirectory() as tmp:
            survey = mod.Survey('mmi', Path(tmp))
            with mock.patch.object(mod.subprocess, 'run', side_effect=subprocess.TimeoutExpired('ssh', 1)):
                self.assertEqual(survey.remote('test.log', mode='snapshot', timeout=1), 124)
            self.assertEqual(json.loads((Path(tmp) / 'report.json').read_text())[0]['exit'], 124)

    def test_corrupt_copy_never_becomes_verified_firmware(self):
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp)
            survey = mod.Survey('mmi', out)
            def remote(name, **kwargs):
                path = out / name
                path.parent.mkdir(parents=True, exist_ok=True)
                if name.startswith('manifest-'):
                    path.write_text('1 9 /eso/lib/libairplay.so\n')
                else:
                    path.write_bytes(b'bad')
                return 0
            survey.remote = remote
            survey.fetch_firmware()
            self.assertFalse((out / 'files/eso/lib/libairplay.so').exists())
            self.assertTrue(any(e.get('status') == 'FAILED transfer/checksum' for e in survey.events))

    def test_finish_surfaces_per_command_failures(self):
        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp) / 'survey'
            out.mkdir()
            (out / 'A.log').write_text('[exit 127]\n[exit 0]\n')
            survey = mod.Survey('mmi', out)
            survey.finish()
            self.assertIn('unavailable_or_failed_commands', (out / 'SUMMARY.txt').read_text())
            self.assertTrue(Path(str(out) + '.tar.gz').exists())

    def test_guard_rejects_host_before_diagnostics(self):
        result = subprocess.run(['sh', str(mod.COLLECTOR)], capture_output=True)
        self.assertEqual(result.returncode, 2)
        self.assertIn(b'QNX head unit required', result.stderr)


if __name__ == '__main__':
    unittest.main()
