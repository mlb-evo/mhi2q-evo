import importlib.util
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import patch
import json
import hashlib
import contextlib
import io

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('collector', ROOT/'scripts/collect_wireless_platform.py')
collector = importlib.util.module_from_spec(spec)
spec.loader.exec_module(collector)


class CollectorTest(unittest.TestCase):
    def test_remote_script(self):
        command = collector.remote_command('a'*32)
        subprocess.run(['sh', '-n'], input=command.encode(), check=True)
        for unavailable in ('printf', 'mkdir', 'dirname', 'cmp', 'cksum'):
            self.assertNotIn(unavailable, command)
        self.assertIn('set -C', command)
        self.assertIn('chmod 700', command)
        self.assertIn("trap 'rm -f", command)
        self.assertNotIn('/mnt/', command)
        with self.assertRaises(ValueError):
            collector.remote_command("a; rm x")

    def test_artifact_validation(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            folder = root/'build/wireless-platform'
            folder.mkdir(parents=True)
            data = bytearray(64)
            data[:7] = b'\x7fELF\x01\x01\x01'
            data[18] = 40
            binary = folder/'wireless_platform_probe'
            manifest = folder/'manifest.json'
            binary.write_bytes(data)
            manifest.write_text(json.dumps({'wireless_platform_probe': hashlib.sha256(data).hexdigest()}))
            with patch.object(collector, 'ROOT', root):
                self.assertEqual(collector.artifact()[0], data)
                binary.write_bytes(data+b'bad')
                with self.assertRaises(ValueError):
                    collector.artifact()
                binary.write_bytes(b'not ELF')
                manifest.write_text(json.dumps({'wireless_platform_probe': hashlib.sha256(b'not ELF').hexdigest()}))
                with self.assertRaises(ValueError):
                    collector.artifact()

    def test_collect_success_failure_timeout(self):
        good = (b'crypto_pair_verify_and_type130=PASS line=0\n'
                b'rng_read_and_x25519=PASS\nloopback_aead_type130=PASS\nCOMPLETE\n')
        scenarios = [(subprocess.CompletedProcess([], 0, good, b''), True),
                     (subprocess.CompletedProcess([], 1, good, b'failed'), False),
                     (subprocess.CompletedProcess([], 0, b'COMPLETE\n', b''), False),
                     (subprocess.TimeoutExpired([], 115, output=b'partial'), False)]
        for result, success in scenarios:
            with self.subTest(result=result), tempfile.TemporaryDirectory() as directory:
                root = Path(directory)
                with patch.object(collector, 'ROOT', root), \
                     patch.object(collector, 'artifact', return_value=(b'ELF fixture', 'hash')), \
                     patch('sys.argv', ['collector', '--target', 'mmi']), \
                     patch.object(collector.subprocess, 'run') as run, \
                     contextlib.redirect_stdout(io.StringIO()):
                    if isinstance(result, Exception):
                        run.side_effect = result
                    else:
                        run.return_value = result
                    self.assertEqual(collector.main(), 0 if success else 1)
                run.assert_called_once()
                self.assertEqual(run.call_args.kwargs['input'], b'ELF fixture')
                self.assertEqual(run.call_args.kwargs['timeout'], 115)
                folder = next((root/'local_logs').iterdir())
                self.assertEqual(folder.stat().st_mode & 0o777, 0o700)
                self.assertEqual((folder/'stdout.txt').stat().st_mode & 0o777, 0o600)
                self.assertEqual((folder/'SUMMARY.txt').read_text().splitlines()[0],
                                 'COMPLETE' if success else 'INCOMPLETE')


if __name__ == '__main__':
    unittest.main()
