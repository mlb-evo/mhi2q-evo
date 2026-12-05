#!/usr/bin/env python3
"""Local package/readback boundaries, private fixture bytes only; no transport."""
import hashlib
from pathlib import Path
import sys
import tempfile
import unittest
import zipfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
import package_native_wireless as package
import verify_native_wireless_readback as readback


class BundleTest(unittest.TestCase):
    def test_java_rejects_retired_phone_history_experiments(self):
        for cls in ('PhoneHistoryModule', 'PhoneHistoryProbe', 'IapHistoryAssembler'):
            with self.subTest(cls=cls), tempfile.TemporaryDirectory() as folder:
                jar = Path(folder) / 'retired.jar'
                with zipfile.ZipFile(jar, 'w') as archive:
                    archive.writestr('com/luka/carplay/phone/' + cls + '.class', b'fixture')
                with self.assertRaisesRegex(ValueError, 'Retired Java projection'):
                    package.validate_java(jar)

    def test_current_runtime_intercept_proof_rejects_old_coverage(self):
        package.validate_runtime_entry_proof({'runtime_constructor_and_32_live_entries': 'PASS'})
        for report in ({}, {'runtime_constructor_and_22_live_entries': 'PASS'},
                       {'runtime_constructor_and_28_live_entries': 'PASS'},
                       {'runtime_constructor_and_29_live_entries': 'PASS'},
                       {'runtime_constructor_and_30_live_entries': 'PASS'},
                       {'runtime_constructor_and_31_live_entries': 'PASS'},
                       {'runtime_constructor_and_32_live_entries': 'FAIL'}):
            with self.assertRaisesRegex(ValueError, 'coverage proof missing'):
                package.validate_runtime_entry_proof(report)

    def test_native_bundle_rejects_automatic_network_observer(self):
        package.validate_no_network_observer(b'receiver-only', {})
        for hook, manifest in ((b'network_observer=v1', {}),
                               (b'/tmp/wcp-net-%ld', {}),
                               (b'receiver-only', {'wireless_net_observer': 'digest'})):
            with self.subTest(hook=hook, manifest=manifest):
                with self.assertRaisesRegex(ValueError, 'rebuild the wireless bundle'):
                    package.validate_no_network_observer(hook, manifest)

    def test_native_bundle_requires_graphical_main_service_and_decoder(self):
        arm = bytearray(64)
        arm[:6] = b'\x7fELF\x01\x01'
        arm[18:20] = b'\x28\x00'
        graphical = bytes(arm) + b'wireless-main-display=1024x480-id59-v1'
        diagnostic = bytes(arm) + b'wireless-main-decode-only=1024x480'
        receiver = b'carplay-wireless-main-receiver=1'
        presentation = receiver + b' carplay-wireless-main-presentation=id59-v1'
        self.assertEqual(package.validate_main_presentation(presentation, graphical),
                         'main-mmi-display-id59-v1')
        for service, decoder in ((receiver, diagnostic), (receiver, graphical),
                                 (presentation, diagnostic), (b'', graphical)):
            with self.subTest(service=service, decoder=decoder):
                with self.assertRaises(ValueError):
                    package.validate_main_presentation(service, decoder)

    def test_complete_install_and_restore_readback_rejects_wrong_files(self):
        with tempfile.TemporaryDirectory() as name:
            expected, received = Path(name) / 'expected', Path(name) / 'received'
            expected.mkdir()
            received.mkdir()
            names = set(readback.INSTALL) | {'smartphone_integrator.original', 'btstack.original',
                                           'carplay_hook.jar.original', 'carplay_hook.jar.alternate.original'}
            names |= set(readback.VIDEOS) | {n + '.original' for n in readback.PFS + readback.VIDEOS}
            for n in names:
                (expected / n).write_bytes(('private-fixture:' + n).encode())
            index = ''.join(hashlib.sha256((expected / n).read_bytes()).hexdigest() + '  ' + n + '\n' for n in sorted(names))
            (expected / 'SHA256SUMS').write_text(index)
            # Install/restore download only installed-file copies, not the bundle.
            for n in readback.INSTALL + readback.VIDEOS:
                (received / ('readback.' + n)).write_bytes((expected / n).read_bytes())
            for n, original in (('smartphone_integrator.stock', 'smartphone_integrator.original'),
                                ('btstack.stock', 'btstack.original'),
                                ('carplay_hook.jar.before-native-si', 'carplay_hook.jar.alternate.original')):
                (received / ('readback.' + n)).write_bytes((expected / original).read_bytes())
            readback.verify(received, 'install', expected)
            missing = received / 'readback.si_wireless.enabled'
            missing.unlink()
            with self.assertRaisesRegex(ValueError, 'Missing/nonregular file'):
                readback.verify(received, 'install', expected)
            missing.write_bytes((expected / 'si_wireless.enabled').read_bytes())
            local = expected / 'si_wireless.enabled'
            local.write_bytes(b'changed local authority')
            with self.assertRaisesRegex(ValueError, 'Bundle SHA-256 mismatch'):
                readback.verify(received, 'install', expected)
            local.write_bytes(missing.read_bytes())
            for n in readback.VIDEOS:
                installed = received / ('readback.' + n)
                installed.write_bytes(b'wrong installed video')
                with self.assertRaisesRegex(ValueError, 'Installed full-file mismatch: ' + n):
                    readback.verify(received, 'install', expected)
                installed.write_bytes((expected / n).read_bytes())
            bad = received / 'readback.libsi_wireless.so'
            bad.write_bytes(b'wrong installed library')
            with self.assertRaisesRegex(ValueError, 'Installed full-file mismatch'):
                readback.verify(received, 'install', expected)
            for n in ('smartphone_integrator.original', 'btstack.original') + tuple(n + '.original' for n in readback.PFS + readback.VIDEOS):
                (received / ('readback.' + n)).write_bytes((expected / n).read_bytes())
            restored = received / 'readback.carplay_hook.jar.restored'
            restored.write_bytes((expected / 'carplay_hook.jar.alternate.original').read_bytes())
            readback.verify(received, 'restore', expected)
            for n in readback.VIDEOS:
                original = received / ('readback.' + n + '.original')
                original.write_bytes(b'wrong restored video')
                with self.assertRaisesRegex(ValueError, 'Installed full-file mismatch: ' + n):
                    readback.verify(received, 'restore', expected)
                original.write_bytes((expected / (n + '.original')).read_bytes())
            restored.write_bytes((expected / 'carplay_hook.jar.original').read_bytes())
            with self.assertRaisesRegex(ValueError, 'actual pre-native backup'):
                readback.verify(received, 'restore', expected)
            for p in expected.iterdir():
                (received / p.name).write_bytes(p.read_bytes())
            (received / 'SHA256SUMS').write_text('foreign index\n')
            with self.assertRaisesRegex(ValueError, 'Checksum index differs'):
                readback.verify(received, None, expected)

    def test_java_cleanup_preserves_independent_classes_and_target(self):
        with tempfile.TemporaryDirectory() as directory:
            jar = Path(directory) / 'test.jar'
            classes = ('ScreenModule', 'CarplayVoiceButton')
            with zipfile.ZipFile(jar, 'w') as z:
                for cls in classes:
                    z.writestr('com/luka/carplay/core/' + cls + '.class', b'\xca\xfe\xba\xbe\x00\x00\x00\x30')
            with self.assertRaisesRegex(ValueError, 'Startup trace class missing'):
                package.validate_java(jar)
            with zipfile.ZipFile(jar, 'a') as z:
                for cls in package.STARTUP_TRACE_CLASSES:
                    z.writestr(cls + '.class', b'\xca\xfe\xba\xbe\x00\x00\x00\x30')
            package.validate_java(jar)
            with zipfile.ZipFile(jar, 'a') as z:
                z.writestr('com/luka/carplay/core/WirelessDeviceInventory.class', b'retired')
            with self.assertRaisesRegex(ValueError, 'Retired Java projection'):
                package.validate_java(jar)

    def test_java_rejects_retired_knob_classes(self):
        with tempfile.TemporaryDirectory() as name:
            for retired in ('WirelessKnobBridge', 'WirelessKnobTransport', 'MainMenuBridge', 'MainMenuController'):
                jar = Path(name) / (retired + '.jar')
                with zipfile.ZipFile(jar, 'w') as z:
                    for cls in ('ScreenModule', 'CarplayVoiceButton', retired):
                        z.writestr('com/luka/carplay/core/' + cls + '.class',
                                   b'\xca\xfe\xba\xbe\x00\x00\x00\x30')
                with self.assertRaisesRegex(ValueError, 'Retired Java projection'):
                    package.validate_java(jar)

    def test_manual_workflow_has_one_whole_bundle_upload(self):
        text = (ROOT / 'docs/installation.md').read_text()
        commands = [line for line in text.splitlines() if line.startswith('scp ')]
        uploads = [line for line in commands if 'mmi:' in line.split()[-1]]
        # One whole-folder upload each: the bundle, and the factory files of the
        # manual factory restore.
        self.assertEqual(sorted(uploads), ['scp -O -r build/native-wireless-recovery mmi:/mnt/app/root/hooks/',
                                           'scp -O -r build/p5092-native-wireless mmi:/mnt/app/root/hooks/'])
        self.assertEqual(len(commands), 4)  # two uploads; one grouped readback per install/restore
        self.assertTrue(all(' -r ' in command for command in commands))
        self.assertTrue(all('mmi:/tmp/' not in command for command in commands))


if __name__ == '__main__':
    unittest.main()
