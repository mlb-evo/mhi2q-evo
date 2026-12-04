"""Exercise the only deployment entry point without HU transport."""
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class DeployTest(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        (self.root / 'scripts').mkdir()
        shutil.copy2(ROOT / 'scripts/deploy.sh', self.root / 'scripts/deploy.sh')
        (self.root / 'scripts/native_wireless_deploy.py').write_text(
            'import sys,json;print(json.dumps(sys.argv[1:]))')
        binary = self.root / 'bin'
        binary.mkdir()
        for name in ('ssh', 'scp'):
            path = binary / name
            path.write_text('#!/bin/sh\necho UNEXPECTED_TRANSPORT >&2\nexit 99\n')
            path.chmod(0o755)
        self.env = dict(os.environ, PATH=str(binary) + ':' + os.environ['PATH'])

    def run_deploy(self, *args):
        result = subprocess.run(['bash', str(self.root / 'scripts/deploy.sh'), *args],
                                cwd='/tmp', env=self.env, capture_output=True, text=True)
        self.assertNotIn('UNEXPECTED_TRANSPORT', result.stderr)
        return result

    def test_help_and_invalid_arguments(self):
        for args, code in [((), 0), (('--help',), 0), (('-h',), 0),
                           (('--unknown',), 2), (('install', '--session', '/tmp/x'), 2),
                           (('collect', '--session'), 2), (('restore', '--session', ''), 2)]:
            self.assertEqual(self.run_deploy(*args).returncode, code)

    def test_retired_variants_cannot_be_installed(self):
        for mode in ('--java', '--auto', '--auto-restore', '--auto-disable', '--video',
                     '--decoder-only', '--capture', '--wireless', '--wireless-test',
                     '--wireless-test-collect', '--wireless-test-restore'):
            self.assertEqual(self.run_deploy(mode).returncode, 2, mode)

    def test_single_profile_dispatch(self):
        for action in ('install', 'collect', 'restore'):
            result = self.run_deploy(action)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(json.loads(result.stdout), [action])
            if action != 'install':
                result = self.run_deploy(action, '--session', 'retained')
                self.assertEqual(result.returncode, 0, result.stderr)
                self.assertEqual(json.loads(result.stdout), [action, '--session', str(Path('/tmp').resolve() / 'retained')])


if __name__ == '__main__':
    unittest.main()
