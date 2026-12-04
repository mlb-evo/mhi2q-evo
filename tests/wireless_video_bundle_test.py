import os
import copy
import json
from pathlib import Path
import sys
import subprocess
from unittest.mock import patch
import tempfile
import unittest
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
import wireless_video_bundle as video


class VideoBundleTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        elf = bytearray(52)
        elf[:6] = b'\x7fELF\1\1'
        elf[18:20] = b'\x28\0'
        (self.root / 'wireless_receiver').write_bytes(elf + video.MARKER)
        (self.root / 'info-profile.json').write_text(json.dumps(video.cluster_view_areas({'displays': [
            {'type': 110, 'widthPixels': 1024, 'heightPixels': 480},
            {'type': 111, 'widthPixels': 1440, 'heightPixels': 455}]})))
        self.manifest = {'video_profile': video.profile(self.root)}

    def test_valid(self):
        self.assertEqual(video.validate(self.root, self.manifest)['width'], 1024)
        with self.assertRaisesRegex(ValueError, 'requires a video profile'):
            video.validate(self.root, {})
        path = self.root / 'wireless_receiver'
        path.write_bytes(path.read_bytes().replace(video.MARKER, b'default'))
        self.assertIsNone(video.validate(self.root, {}))

    def test_main_only_and_hook_mismatch(self):
        info = json.loads((self.root / 'info-profile.json').read_bytes())
        info['displays'] = info['displays'][:1]
        (self.root / 'info-profile.json').write_text(json.dumps(info))
        hook = self.root / 'libbt_wireless.so'
        hook.write_bytes(b'fixture --video=main')
        profile = video.profile(self.root)
        self.assertEqual(profile['mode'], 'service-main-only-v1')
        self.assertNotIn('cluster_width', profile)
        self.assertEqual(video.validate(self.root, {'video_profile': profile}), profile)
        hook.write_bytes(b'fixture --video=both')
        with self.assertRaisesRegex(ValueError, 'hook video mode'):
            video.profile(self.root)

    def test_unified_profile_validates_core_info_without_legacy_bt_argv(self):
        (self.root / 'libbt_wireless.so').write_bytes(b'bootstrap hook without receiver argv')
        with self.assertRaisesRegex(ValueError, 'hook video mode'):
            video.validate(self.root, self.manifest)
        self.manifest['native_bt_bootstrap'] = 'cbt1-si-session-listener-v1'
        self.assertEqual(video.validate(self.root, self.manifest)['width'], 1024)
        # Ownership/helper validation is a separate mandatory package gate.
        (self.root / 'wireless_receiver').write_bytes(b'corrupt')
        with self.assertRaisesRegex(ValueError, 'ARM video-SETUP'):
            video.validate(self.root, self.manifest)

    def test_mixed_receiver(self):
        with (self.root / 'wireless_receiver').open('ab') as out:
            out.write(b'different build')
        with self.assertRaisesRegex(ValueError, 'mismatch'):
            video.validate(self.root, self.manifest)

    def test_old_profile_rejected(self):
        self.manifest['video_profile']['mode'] = 'main-and-cluster-decode-only'
        with self.assertRaisesRegex(ValueError, 'mismatch'):
            video.validate(self.root, self.manifest)

    def test_cluster_geometry_mismatch(self):
        info=json.loads((self.root/'info-profile.json').read_bytes())
        info['displays'][1]['heightPixels']=570
        (self.root/'info-profile.json').write_text(json.dumps(info))
        with self.assertRaisesRegex(ValueError,'Cluster display'):
            video.profile(self.root)

    def test_missing_views_rejected(self):
        info = json.loads((self.root / 'info-profile.json').read_bytes())
        del info['displays'][1]['viewAreas']
        (self.root / 'info-profile.json').write_text(json.dumps(info))
        with self.assertRaisesRegex(ValueError, 'viewAreas'):
            video.profile(self.root)

    def test_legacy_main_type_rejected(self):
        info = json.loads((self.root / 'info-profile.json').read_text())
        info['displays'][0]['type'] = 0
        (self.root / 'info-profile.json').write_text(json.dumps(info))
        with self.assertRaisesRegex(ValueError, 'Main display'):
            video.profile(self.root)

    def test_wrong_geometry(self):
        (self.root / 'info-profile.json').write_text(json.dumps({'displays': [
            {'widthPixels': 1440, 'heightPixels': 456}]}))
        with self.assertRaisesRegex(ValueError, '/info'):
            video.profile(self.root)

    def test_wrong_binary_and_imports(self):
        path = self.root / 'wireless_receiver'
        path.write_bytes(path.read_bytes().replace(video.MARKER, b'VC-profile'))
        with self.assertRaisesRegex(ValueError, 'ARM'):
            video.profile(self.root)
    def test_preflight_requires_installed_service(self):
        for name in video.SERVICE_FILES:
            path = self.root / name
            path.write_bytes(b'fixture')
            path.chmod(0o700)
        (self.root / 'carplay_video_auto.enabled').touch()
        with patch.object(video, 'SERVICE_DIR', str(self.root)):
            command = video.preflight_command()
            self.assertEqual(subprocess.run(['sh', '-c', command], capture_output=True).returncode, 0)
            (self.root / 'carplay_video_auto.enabled').unlink()
            self.assertEqual(subprocess.run(['sh', '-c', command], capture_output=True).returncode, 1)
            (self.root / 'carplay_video_auto.enabled').touch()
            (self.root / 'wireless_video_decoder').unlink()
            result = subprocess.run(['sh', '-c', command], capture_output=True)
            self.assertEqual(result.returncode, 1)
            self.assertIn(b'Missing video service executable', result.stderr)

    def test_retired_and_invalid_build_flags(self):
        root = Path(__file__).resolve().parents[1]
        cases = [
            ('build_wireless_receiver.sh', 'WIRELESS_VIDEO', 'main'),
            ('build_wireless_receiver_host.sh', 'WIRELESS_HOST_MAIN', '1'),
            ('build_airplay_video.sh', 'WIRELESS_VIDEO', 'cluster'),
            ('build_airplay_video.sh', 'CARPLAY_DECODER_PROFILE', 'unknown'),
            ('build_airplay_video.sh', 'CARPLAY_WIRELESS_MAIN', '1'),
            ('build_airplay_video.sh', 'CARPLAY_VIDEO_MAIN', 'main'),
        ]
        for script, key, value in cases:
            with self.subTest(script=script, key=key):
                result = subprocess.run(['bash', str(root/'scripts'/script)],
                                        env={**os.environ, key: value}, capture_output=True)
                self.assertEqual(result.returncode, 2, result.stderr)

    def test_fixed_preflight(self):
        command = video.preflight_command()
        for forbidden in ('printf', 'mkdir', 'dirname', 'cksum', 'cmp', 'ldd'):
            self.assertNotIn(forbidden, command)
        for name in video.SERVICE_FILES:
            self.assertIn('Missing video service executable: ' + name, command)
        altered = copy.deepcopy(self.manifest)
        altered['video_profile']['service_build'] = 'old'
        with self.assertRaises(ValueError):
            video.validate(self.root, altered)


if __name__ == '__main__':
    unittest.main()
