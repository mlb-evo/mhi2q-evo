"""Regression coverage for shared HU transport; no actual SSH calls."""
from pathlib import Path
import subprocess
import sys
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
import hu_remote as m


class RemoteTest(unittest.TestCase):
    def test_readonly_script_uses_short_argv_and_preserves_binary_output(self):
        command = 'echo snapshot\n' + '# saved diagnostic\n' * 600
        result = subprocess.CompletedProcess([], 0, b'\x00\xffcomplete', b'')
        with patch.object(m.subprocess, 'run', return_value=result) as run:
            self.assertEqual(m.Remote('fixture').run(command, read_only=True), b'\x00\xffcomplete')
        argv = run.call_args.args[0]
        self.assertEqual(argv[-1], 'sh -s')
        self.assertNotIn(command, argv)
        self.assertEqual(run.call_args.kwargs['input'], ('set -eu\n' + command + '\n').encode())

    def test_ssh_option_target_rejected(self):
        with self.assertRaises(ValueError):
            m.Remote('-oProxyCommand=bad')

    def test_banner_does_not_hide_exit_and_command(self):
        result = subprocess.CompletedProcess([], 1, b'', b'Audi MMI banner\n')
        with patch.object(m.subprocess, 'run', return_value=result):
            with self.assertRaises(RuntimeError) as raised:
                m.Remote('mmi').run('test -f /missing')
        self.assertIn('exit=1', str(raised.exception))
        self.assertIn('test -f /missing', str(raised.exception))

    def test_read_retries_discard_partial_bytes(self):
        failed = subprocess.CompletedProcess([], 255, b'partial', b'timeout')
        success = subprocess.CompletedProcess([], 0, b'complete', b'banner')
        with patch.object(m.subprocess, 'run', side_effect=[failed, success]) as run, \
                patch.object(m.time, 'sleep'):
            self.assertEqual(m.Remote('mmi').run('cat /file', read_only=True), b'complete')
            self.assertEqual(run.call_count, 2)

    def test_read_timeout_retries_are_bounded(self):
        with patch.object(m.subprocess, 'run', side_effect=subprocess.TimeoutExpired('ssh', 180)) as run, \
                patch.object(m.time, 'sleep'):
            with self.assertRaisesRegex(RuntimeError, 'after 3 attempt'):
                m.Remote('mmi').run('cat /file', read_only=True)
            self.assertEqual(run.call_count, 3)

    def test_mutation_never_retried_even_on_disconnect(self):
        for error in [subprocess.CompletedProcess([], 255, b'', b'timeout'),
                      subprocess.TimeoutExpired('ssh', 180)]:
            with self.subTest(error=type(error).__name__):
                kwargs = {'side_effect': error} if isinstance(error, Exception) else {'return_value': error}
                with patch.object(m.subprocess, 'run', **kwargs) as run:
                    with self.assertRaises(RuntimeError):
                        m.Remote('mmi').run('cat > /stage', b'payload')
                    self.assertEqual(run.call_count, 1)

    def test_remote_file_error_not_retried(self):
        with patch.object(m.subprocess, 'run', return_value=
                          subprocess.CompletedProcess([], 1, b'', b'missing file')) as run:
            with self.assertRaises(RuntimeError):
                m.Remote('mmi').run('cat /file', read_only=True)
            self.assertEqual(run.call_count, 1)


if __name__ == '__main__':
    unittest.main()
