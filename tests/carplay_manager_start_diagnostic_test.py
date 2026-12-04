"""Run the user diagnostic against local synthetic processes, never the HU."""
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class DiagnosticTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.manager = self.root / 'manager'
        self.script = self.root / 'diagnose.sh'
        text = (ROOT / 'scripts/diagnose_carplay_manager_start.sh').read_text()
        text = text.replace('/mnt/app/root/hooks/carplay_manager', str(self.manager))
        text = text.replace('/dev/eso/dio_manager', str(self.root / 'endpoint'))
        text = text.replace('/tmp/carplay-manager.log', str(self.root / 'manager.log'))
        self.script.write_text(text.replace('sleep 8', 'sleep 1').replace('sleep 2', 'sleep 1'))

    def run_diagnostic(self, program):
        self.manager.write_text('#!/bin/sh\n' + program)
        self.manager.chmod(0o755)
        return subprocess.run(['sh', str(self.script)], capture_output=True, text=True, timeout=10)

    def test_early_failure_keeps_stderr_and_exit_status(self):
        result = self.run_diagnostic('echo native-start-failed >&2\nexit 7\n')
        self.assertEqual(result.returncode, 7)
        self.assertIn('native-start-failed', result.stderr)
        self.assertIn('DIAGNOSTIC_EXIT=7', result.stdout)
        self.assertNotIn('DIAGNOSTIC_STOP', result.stdout)

    def test_live_process_is_stopped(self):
        result = self.run_diagnostic("trap 'exit 0' TERM\nwhile :; do sleep 1; done\n")
        self.assertEqual(result.returncode, 0)
        self.assertIn('DIAGNOSTIC_STOP=TERM', result.stdout)
        self.assertIn('DIAGNOSTIC_EXIT=0', result.stdout)

    def test_term_ignoring_child_is_killed(self):
        result = self.run_diagnostic("trap '' TERM\nwhile :; do sleep 1; done\n")
        self.assertNotEqual(result.returncode, 0)
        self.assertIn('DIAGNOSTIC_STOP=KILL', result.stdout)

    def test_foreign_owner_is_preserved(self):
        (self.root / 'endpoint').write_text('foreign\n')
        result = self.run_diagnostic('exit 99\n')
        self.assertEqual(result.returncode, 1)
        self.assertIn('STOP: existing Agent owner', result.stdout)
        self.assertEqual((self.root / 'endpoint').read_text(), 'foreign\n')
        self.assertNotIn('DIAGNOSTIC_PID', result.stdout)


if __name__ == '__main__':
    unittest.main()
