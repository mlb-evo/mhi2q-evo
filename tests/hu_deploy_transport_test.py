"""Bounded deployment transport with no real network calls."""
from pathlib import Path
import subprocess
import sys
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
import hu_deploy_transport as m


class TransportTest(unittest.TestCase):
    def test_timeout_stops_without_retry(self):
        for tool in ('ssh', 'scp'):
            with self.subTest(tool=tool), patch.object(
                    m.subprocess, 'run', side_effect=subprocess.TimeoutExpired(tool, 180)) as run:
                self.assertEqual(m.main([tool, 'mmi', 'sync']), 124)
                self.assertEqual(run.call_count, 1)
                self.assertEqual(run.call_args.kwargs['timeout'], 180)
                self.assertEqual(run.call_args.kwargs['stdin'], subprocess.DEVNULL)

    def test_error_preserved_without_retry(self):
        with patch.object(m.subprocess, 'run', return_value=
                          subprocess.CompletedProcess([], 255)) as run:
            self.assertEqual(m.main(['ssh', 'mmi', 'sync']), 255)
            self.assertEqual(run.call_count, 1)

    def test_capture_returns_stdout_once(self):
        with patch.object(m.subprocess, 'run', return_value=
                          subprocess.CompletedProcess([], 0, stdout='COLLECT_LOG a\n')) as run:
            self.assertEqual(m.capture(['ssh', 'mmi', 'true']), (0, 'COLLECT_LOG a\n'))
            self.assertEqual(run.call_count, 1)
            self.assertEqual(run.call_args.kwargs['stdout'], subprocess.PIPE)
        with patch.object(m.subprocess, 'run', side_effect=subprocess.TimeoutExpired('ssh', 180)):
            self.assertEqual(m.capture(['ssh', 'mmi', 'true']), (124, None))


if __name__ == '__main__':
    unittest.main()
