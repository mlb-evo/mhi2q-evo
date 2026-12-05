#!/usr/bin/env python3
"""Full reviewed profile matching, local files only."""
from pathlib import Path
import os
import subprocess
import tempfile
import unittest
from scripts.generate_si_managed_profile import generate

ROOT = Path(__file__).resolve().parents[1]


class ProfileTest(unittest.TestCase):
    def test_exact_profile(self):
        source = ROOT / 'deploy/unified_manager/smartphone_integrator.json'
        raw = source.read_bytes()
        with tempfile.TemporaryDirectory(prefix='si-managed-profile-') as directory:
            p = Path(directory)
            (p / 'p5092_managed_profile.h').write_text(generate(source))
            (p / 'main.c').write_text('#include "managed_profile.h"\n'
                                     'int main(int argc,char **argv) { return argc != 2 || !si_managed_profile_matches(argv[1]); }\n')
            executable = p / 'check'
            subprocess.run(['cc', '-std=c99', '-Wall', '-Wextra', '-Werror',
                            '-fsanitize=address,undefined', '-I' + str(p),
                            '-I' + str(ROOT / 'src/hook_smartphone_integrator'),
                            str(p / 'main.c'), str(ROOT / 'src/hook_smartphone_integrator/managed_profile.c'),
                            '-o', str(executable)], check=True)
            sample = p / 'config'
            for data, success in ((raw, True), (raw[:-1], False), (raw + b'\n', False),
                                  (raw.replace(b'--si-session', b'--no-session'), False),
                                  ((ROOT / 'deploy/native_wireless/factory/smartphone_integrator.json').read_bytes(), False)):
                sample.write_bytes(data)
                sample.chmod(0o400)
                self.assertEqual(subprocess.run([str(executable), str(sample)]).returncode == 0, success)
                self.assertEqual(sample.read_bytes(), data)
                sample.chmod(0o600)
            self.assertNotEqual(subprocess.run([str(executable), str(p)]).returncode, 0)
            os.mkfifo(p / 'fifo')
            self.assertNotEqual(subprocess.run([str(executable), str(p / 'fifo')], timeout=5).returncode, 0)


if __name__ == '__main__':
    unittest.main()
