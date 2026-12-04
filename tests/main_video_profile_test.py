import sys
import os
import subprocess
from pathlib import Path
import unittest
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
import main_video_profile


class MainVideoProfileTest(unittest.TestCase):
    def test_retired_build_settings_are_rejected_before_docker(self):
        script = Path(__file__).resolve().parents[1] / 'scripts/build_airplay_video.sh'
        for settings in ({'CARPLAY_DECODER_PROFILE': 'main-diagnostic'},
                         {'CARPLAY_VIDEO_MAIN': '1', 'CARPLAY_MAIN_PRESENTATION': '0'}):
            env = dict(os.environ, **settings)
            result = subprocess.run(['bash', str(script)], env=env, capture_output=True, text=True)
            self.assertEqual(result.returncode, 2)
            self.assertNotIn('permission denied', result.stderr)

    def test_pairing_and_explicit_selection(self):
        service = b'carplay-wireless-main-receiver=1'
        graphical_service = service + b'carplay-wireless-main-presentation=id59-v1'
        elf = bytearray(52)
        elf[:6] = b'\x7fELF\x01\x01'
        elf[18:20] = b'\x28\x00'
        headless = elf + b'wireless-main-decode-only=1024x480'
        graphical = elf + b'wireless-main-display=1024x480-id59-v1'
        with self.assertRaises(ValueError):
            main_video_profile.validate(service, headless, False)
        self.assertEqual(main_video_profile.validate(graphical_service, graphical, True),
                         'main-mmi-display-id59-v1')
        for a, b, selected in ((service, graphical, False), (graphical_service, headless, True),
                               (graphical_service, graphical, False), (service, headless, True),
                               (graphical_service, graphical + headless, True)):
            with self.assertRaises(ValueError):
                main_video_profile.validate(a, b, selected)
        self.assertIsNone(main_video_profile.validate(b'default service', None, False))
        with self.assertRaises(ValueError):
            main_video_profile.validate(service, b'not an ELF', False)
        with self.assertRaises(ValueError):
            main_video_profile.validate(b'carplay-wireless-main-presentation=id59-v1', graphical, True)


if __name__ == '__main__':
    unittest.main()
