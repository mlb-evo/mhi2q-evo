import contextlib
import hashlib
import importlib.util
import io
import json
from pathlib import Path
import subprocess
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location(
    'collector', ROOT / 'scripts/collect_p5092_comm_libraries.py')
collector = importlib.util.module_from_spec(spec)
spec.loader.exec_module(collector)


class CollectorTest(unittest.TestCase):
    def test_discovery_has_no_remote_mutations_or_unavailable_utilities(self):
        command = collector.discovery_command()
        subprocess.run(['sh', '-n'], input=command.encode(), check=True)
        for word in ('printf', 'mkdir', 'dirname', 'cmp', 'cksum', 'mount',
                     'chmod', 'rm ', 'cp ', 'kill', 'dio_manager'):
            self.assertNotIn(word, command)
        self.assertNotIn('/tmp', command)
        self.assertNotIn('> /', command)
        self.assertIn('[ -f "$base/libcomm.so" ]', command)

    def test_one_recursive_scp_and_host_validation(self):
        for scp_exit, malformed in ((0, False), (1, False), (0, True)):
            with self.subTest(scp_exit=scp_exit, malformed=malformed), \
                    tempfile.TemporaryDirectory() as directory:
                session = Path(directory)
                calls = []
                header = bytearray(52)
                header[:7] = b'\x7fELF\x01\x01\x01'
                header[18] = 40

                def fake_run(command, **kwargs):
                    calls.append(command)
                    if command[0] == 'ssh':
                        return subprocess.CompletedProcess(
                            command, 0, b'COMM_LIBRARY_DIRECTORY=/lib\n', b'')
                    self.assertEqual(command[0], 'scp')
                    folder = session / 'files/lib'
                    folder.mkdir()
                    for name in collector.REQUIRED:
                        (folder / name).write_bytes(b'bad' if malformed else header)
                    return subprocess.CompletedProcess(command, scp_exit)

                with patch.object(collector.subprocess, 'run', side_effect=fake_run), \
                        contextlib.redirect_stdout(io.StringIO()):
                    report = collector.collect('mmi', session)
                self.assertEqual([c[0] for c in calls], ['ssh', 'scp'])
                self.assertEqual(calls[1][-2:], ['mmi:/lib', str(session / 'files')])
                self.assertIn('-O', calls[1])
                self.assertIn('-r', calls[1])
                self.assertEqual(report['complete'], scp_exit == 0 and not malformed)
                self.assertEqual(json.loads((session / 'report.json').read_text()), report)
                if not malformed:
                    self.assertEqual(report['files'][0]['sha256'],
                                     hashlib.sha256(header).hexdigest())

    def test_discovery_failure_and_timeout_do_not_attempt_scp(self):
        outcomes = [subprocess.CompletedProcess([], 2, b'', b'missing'),
                    subprocess.CompletedProcess([], 0,
                                                b'COMM_LIBRARY_DIRECTORY=/etc\n', b''),
                    subprocess.CompletedProcess([], 0,
                        b'COMM_LIBRARY_DIRECTORY=/lib\nCOMM_LIBRARY_DIRECTORY=/eso/lib\n', b''),
                    subprocess.TimeoutExpired(['ssh'], 30)]
        for outcome in outcomes:
            with self.subTest(outcome=outcome), tempfile.TemporaryDirectory() as directory:
                with patch.object(collector.subprocess, 'run') as run, \
                        contextlib.redirect_stdout(io.StringIO()):
                    if isinstance(outcome, Exception):
                        run.side_effect = outcome
                    else:
                        run.return_value = outcome
                    report = collector.collect('mmi', Path(directory))
                self.assertFalse(report['complete'])
                self.assertIsNone(report['scp_command'])
                run.assert_called_once()
                self.assertTrue((Path(directory) / 'report.json').is_file())

    def test_dry_run_never_connects(self):
        with patch('sys.argv', ['collector', '--dry-run']), \
                patch.object(collector.subprocess, 'run') as run, \
                contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(collector.main(), 0)
        run.assert_not_called()
        with self.assertRaises(ValueError):
            collector.scp_command('mmi', '/lib;bad', Path('/tmp/capture'))


if __name__ == '__main__':
    unittest.main()
