"""Check actual compiler dependencies across AirPlay transport boundaries."""
import os
from pathlib import Path
import shlex
import subprocess
import unittest

ROOT = Path(__file__).resolve().parents[1]


class AirPlayBoundaryTest(unittest.TestCase):
    def dependencies(self, sources):
        command = shlex.split(os.environ.get('CC', 'cc')) + [
            '-MM', '-Isrc/carplay_manager', '-Isrc/common', '-Ithird_party/mbedtls/include',
            '-DMBEDTLS_CONFIG_FILE="airplay/pairing/pair_mbedtls_config.h"',
        ] + list(sources)
        output = subprocess.check_output(command, cwd=ROOT, text=True)
        return {path for word in output.replace('\\\n', ' ').split()
                if not word.endswith(':') and
                (path := (ROOT / word).resolve()).is_relative_to(ROOT)}

    def test_library_has_no_application_dependencies(self):
        sources = (ROOT / 'src/carplay_manager/airplay/sources.list').read_text().splitlines()
        for path in self.dependencies(sources):
            self.assertTrue(
                path.is_relative_to(ROOT / 'src/carplay_manager/airplay') or
                path.is_relative_to(ROOT / 'src/common') or
                path.is_relative_to(ROOT / 'third_party'), str(path))

    def test_carplay_descriptions_have_no_application_dependencies(self):
        sources = [str(path.relative_to(ROOT)) for path in
                   (ROOT / 'src/carplay_manager/profile').glob('*.c')]
        self.assertTrue(sources)
        for path in self.dependencies(sources):
            allowed = ('src/carplay_manager/profile', 'src/carplay_manager/airplay',
                       'src/carplay_manager/input', 'src/carplay_manager/iap2',
                       'src/common', 'third_party')
            self.assertTrue(any(path.is_relative_to(ROOT / directory) for directory in allowed),
                            str(path))

    def test_dnssd_has_only_platform_dependencies(self):
        sources = (ROOT / 'src/carplay_manager/dnssd/sources.list').read_text().splitlines()
        for path in self.dependencies(sources):
            self.assertTrue(path.is_relative_to(ROOT / 'src/carplay_manager/dnssd') or
                            path == ROOT / 'src/common/async_log.h', str(path))

    def test_wired_has_no_wireless_dependencies(self):
        sources = [str(path.relative_to(ROOT)) for path in
                   (ROOT / 'src/carplay_manager/usb').rglob('*.c')]
        private = ROOT / 'src/carplay_manager/wlan'
        self.assertTrue(sources)
        for path in self.dependencies(sources):
            self.assertFalse(path.is_relative_to(private), str(path))


if __name__ == '__main__':
    unittest.main()
