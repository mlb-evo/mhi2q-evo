#!/usr/bin/env python3
"""Full reviewed profile matching, local files only."""
from pathlib import Path
import json
import os
import subprocess
import tempfile
import unittest
from scripts.generate_si_managed_profile import generate
from scripts.package_carplay_manager import load_config

ROOT = Path(__file__).resolve().parents[1]


class ProfileTest(unittest.TestCase):
    def test_exact_profile(self):
        source = ROOT / 'deploy/unified_manager/smartphone_integrator.json'
        raw = source.read_bytes()
        value = load_config(source)
        self.assertEqual(json.loads((ROOT / 'deploy/smartphone_integrator/carplay_child.json').read_text()),
                         value['children']['carplay'])
        legacy = load_config(ROOT / 'deploy/carplay_manager/smartphone_integrator.json')
        self.assertEqual(value['children']['carplay']['params'],
                         '--si-session /tmp/carplay-manager-session.sock')
        legacy['children']['carplay']['params'] = value['children']['carplay']['params']
        self.assertEqual(value['children']['carplay']['exec'], 'carplay_manager')
        self.assertEqual(value, legacy)
        self.assertEqual((source.parent / 'smartphone_integrator.json.original').read_bytes(),
                         (ROOT / 'deploy/carplay_manager/smartphone_integrator.json.original').read_bytes())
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
                                  ((ROOT / 'deploy/carplay_manager/smartphone_integrator.json').read_bytes(), False)):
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
