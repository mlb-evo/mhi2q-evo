#!/usr/bin/env python3
"""Local launcher/CRC tests; no HU connections or native firmware execution."""
from pathlib import Path
import os
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class LauncherTest(unittest.TestCase):
    def test_crc_enable_and_same_pid_exec(self):
        with tempfile.TemporaryDirectory(prefix='si-loader-') as directory:
            p = Path(directory)
            stock, library, enable, log = (p / n for n in ('stock', 'library.so', 'enable', 'log'))
            stock.write_text('#!/bin/sh\necho "$LD_PRELOAD"\necho "$1"\necho "$$"\n')
            stock.chmod(0o700)
            library.write_bytes(b'host fixture, not loaded by macOS LD_PRELOAD')
            host = p / 'hook-host'
            host.write_bytes(stock.read_bytes())
            host.chmod(0o700)
            executable = p / 'launcher'
            args = ['cc', '-std=c99', '-Wall', '-Wextra', '-Werror', '-pthread',
                    '-fsanitize=address,undefined']
            for key, value in (('ORIGINAL', stock), ('HOST', host), ('LIBRARY', library), ('ENABLE', enable), ('LOG', log)):
                args.append('-DSI_LOADER_%s="%s"' % (key, value))
            subprocess.run(args + [str(ROOT / 'src/si_loader_launcher/si_loader_launcher.c'),
                                   str(ROOT / 'src/common/async_log.c'), '-o', str(executable)], check=True)
            env = dict(os.environ, LD_PRELOAD='previous-independent-hook.so')
            # The complete read-only enable file is not consumed or rewritten.
            enable.write_bytes(b'p5092-native-wireless-v1\n')
            enable.chmod(0o400)
            process = subprocess.Popen([str(executable), 'native-argv-preserved'],
                                       stdout=subprocess.PIPE, env=env)
            output = process.communicate()[0].decode().splitlines()
            self.assertEqual(process.returncode, 0)
            self.assertEqual(output, [str(library) + ':previous-independent-hook.so',
                                      'native-argv-preserved', str(process.pid)])
            self.assertEqual(enable.read_bytes(), b'p5092-native-wireless-v1\n')
            self.assertIn('executing prepared SI with native wireless hook', log.read_text())
            self.assertIn('async-log shutdown', log.read_text())
            enable.chmod(0o600)
            enable.write_bytes(b'foreign-enable\n')
            output = subprocess.check_output([str(executable), 'unchanged'], env=env).decode().splitlines()
            self.assertEqual(output[:2], ['previous-independent-hook.so', 'unchanged'])
            self.assertIn('executing stock SI without native wireless enable', log.read_text())
            enable.write_bytes(b'p5092-native-wireless-v1\n')
            host.write_bytes(b'invalid prepared executable\n')
            output = subprocess.check_output([str(executable), 'invalid-host'], env=env).decode().splitlines()
            self.assertEqual(output[:2], ['previous-independent-hook.so', 'invalid-host'])
            self.assertIn('exec failed errno=', log.read_text())
            host.unlink()
            output = subprocess.check_output([str(executable), 'missing-host'], env=env).decode().splitlines()
            self.assertEqual(output[:2], ['previous-independent-hook.so', 'missing-host'])
            for data, literal in ((b'', b'4294967295 0'), (b'123456789', b'930766865 9'),
                                  (bytes(range(256)) * 67, None)):
                source = p / 'input'
                source.write_bytes(data)
                actual = subprocess.check_output([str(executable), '--cksum', str(source)]).strip()
                independent = subprocess.check_output(['cksum'], input=data).strip()
                self.assertEqual(actual, independent)
                if literal:
                    self.assertEqual(actual, literal)
            link = p / 'symlink'
            link.symlink_to(source)
            self.assertNotEqual(subprocess.run([str(executable), '--cksum', str(link)]).returncode, 0)


if __name__ == '__main__':
    unittest.main()
