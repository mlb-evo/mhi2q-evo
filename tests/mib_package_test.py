"""M.I.B. SD path: installer from FAT, GEM menu scripts and SD packaging. Local fake filesystem only."""
import hashlib
from pathlib import Path
import os
import re
import shutil
import subprocess
import sys
import unittest
from unittest.mock import patch
import zipfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
sys.path.insert(0, str(ROOT / 'tests'))
import single_profile_bundle as single
import single_profile_history as history
import package_mib
import single_profile_install_test as unit_fixture

crc = unit_fixture.crc

MIB = ROOT / 'deploy/mib'
INSTALLER = ROOT / 'deploy/native_wireless/install_native_wireless.sh'


def crc_text(data):
    return subprocess.check_output(['cksum'], input=data).decode()


class SdFixture(unittest.TestCase):
    """The single-profile fake unit, with the bundle copied onto a fake SD card."""
    FACTORY = unit_fixture.SingleProfileTest.FACTORY
    setUp_unit = unit_fixture.SingleProfileTest.setUp
    run_action = unit_fixture.SingleProfileTest.run_action
    assert_base = unit_fixture.SingleProfileTest.assert_base

    def setUp(self):
        self.setUp_unit()
        self.fake_targets = tuple((name, str(target), mode) for name, target, mode in self.targets)
        targets = patch.object(single, 'TARGETS', self.fake_targets)
        targets.start()
        self.addCleanup(targets.stop)
        self.sd = self.root / 'fs/sda0/mod/mhi2q-evo'
        # FAT cannot hold symlinks: any ln on the card fails.
        shims = self.root / 'shims'
        shims.mkdir()
        (shims / 'ln').write_text('#!/bin/sh\necho "ln: Function not implemented" >&2\nexit 1\n')
        (shims / 'ln').chmod(0o755)
        self.env = dict(os.environ, PATH=str(shims) + ':' + os.environ['PATH'])

    def copy_to_sd(self, bundle=None):
        if self.sd.exists():
            shutil.rmtree(self.sd)
        shutil.copytree(bundle or self.bundle, self.sd)

    def run_sd(self, action, success=True):
        result = subprocess.run(['sh', str(self.sd / 'install_native_wireless.sh'), action],
                                capture_output=True, text=True, env=self.env)
        if success:
            self.assertEqual(result.returncode, 0, result.stderr)
        else:
            self.assertNotEqual(result.returncode, 0, result.stdout)
        return result

    def current(self):
        return {name: target.read_bytes() if target.exists() else None for name, target, _ in self.targets}

    def make_fresh(self, bundle):
        """Turn a bundle into a newer build: other payloads and token."""
        for name, _, _ in self.targets:
            payload = bundle / name
            if name == 'si_loader_launcher':
                payload.write_bytes(payload.read_bytes() + b'# fresh build\n')
            else:
                payload.write_bytes(b'fresh-build:' + name.encode())
            (bundle / (name + '.cksum')).write_bytes(crc(payload))
        (bundle / 'transaction-token').write_text('b' * 32 + '\n')
        (bundle / 'transaction-token.cksum').write_bytes(crc(bundle / 'transaction-token'))

    def assert_installed_from(self, bundle):
        for name, target, _ in self.targets:
            self.assertEqual(target.read_bytes(), (bundle / name).read_bytes(), name)

    def add_known(self, bundle, build_id, cksums):
        for name, value in cksums.items():
            (bundle / ('%s.known.%s.cksum' % (name, build_id))).write_text(value)

    def write_known_list(self, bundle, ids):
        (bundle / 'known-builds').write_text(''.join(i + '\n' for i in ids))
        (bundle / 'known-builds.cksum').write_bytes(crc(bundle / 'known-builds'))

    def installed_cksums(self):
        return {name: crc_text(target.read_bytes()) if target.exists() else 'absent\n'
                for name, target, _ in self.targets}


class SdInstallerTest(SdFixture):
    def test_sd_install_and_restore_write_report_without_links(self):
        self.copy_to_sd()
        self.run_sd('install')
        self.assertEqual(sorted(p.name for p in self.sd.glob('readback.*')), ['readback.report'])
        self.assert_installed_from(self.sd)
        single.verify_report(self.sd / 'readback.report', 'install', self.sd, crc_text)
        self.run_sd('restore')
        self.assert_base()
        single.verify_report(self.sd / 'readback.report', 'restore', self.sd, crc_text)
        with self.assertRaisesRegex(ValueError, 'header'):
            single.verify_report(self.sd / 'readback.report', 'install', self.sd, crc_text)

    def test_report_rejects_other_bytes(self):
        self.copy_to_sd()
        self.run_sd('install')
        report = self.sd / 'readback.report'
        lines = report.read_text().splitlines()
        lines[5] = '1 1|' + lines[5].rpartition('|')[2]
        report.write_text('\n'.join(lines) + '\n')
        with self.assertRaisesRegex(ValueError, 'differs'):
            single.verify_report(report, 'install', self.sd, crc_text)

    def test_hooks_staging_installs_without_links_and_writes_report(self):
        result = subprocess.run(['sh', str(self.script), 'install'], capture_output=True, text=True, env=self.env)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(sorted(p.name for p in self.bundle.glob('readback.*')), ['readback.report'])
        single.verify_report(self.bundle / 'readback.report', 'install', self.bundle, crc_text)

    def test_check_classifies_and_changes_nothing(self):
        self.copy_to_sd()
        before = self.current()
        self.assertIn('STATE factory', self.run_sd('check').stdout)
        self.assertEqual(self.current(), before)
        self.assertFalse((self.sd / 'target-before.txt').exists())
        self.assertFalse((self.hooks / 'carplay-manager.install-lock').exists())
        self.run_sd('install')
        self.assertIn('STATE current', self.run_sd('check').stdout)
        name, target, _ = self.targets[0]
        target.write_bytes(b'foreign bytes')
        self.assertIn('STATE unknown', self.run_sd('check').stdout)

    def test_update_accepts_one_known_build_including_pre_menu_absence(self):
        self.copy_to_sd()
        self.run_sd('install')
        # The earlier build had no GEM menu: its menu targets are absent.
        for name, target, _ in self.targets:
            if name in {row[0] for row in single.MENU_TARGETS}:
                target.unlink()
        old = self.installed_cksums()
        self.make_fresh(self.sd)
        self.assertIn('STATE unknown', self.run_sd('check').stdout)
        self.add_known(self.sd, 'c' * 32, old)
        self.write_known_list(self.sd, ['c' * 32])
        self.assertIn('STATE update', self.run_sd('check').stdout)
        self.run_sd('install')
        self.assert_installed_from(self.sd)
        single.verify_report(self.sd / 'readback.report', 'install', self.sd, crc_text)
        self.run_sd('restore')
        self.assert_base()

    def test_update_rejects_a_mix_of_two_known_builds(self):
        self.copy_to_sd()
        self.run_sd('install')
        installed = self.installed_cksums()
        first, second = self.targets[0][0], self.targets[1][0]
        self.make_fresh(self.sd)
        self.add_known(self.sd, 'c' * 32, dict(installed, **{first: '1 1\n'}))
        self.add_known(self.sd, 'd' * 32, dict(installed, **{second: '1 1\n'}))
        self.write_known_list(self.sd, ['c' * 32, 'd' * 32])
        before = self.current()
        self.assertIn('STATE unknown', self.run_sd('check').stdout)
        self.assertIn('STOP:', self.run_sd('install', False).stderr)
        self.assertEqual(self.current(), before)
        self.assertFalse((self.hooks / 'carplay-manager.install-lock').exists())

    def test_known_build_list_is_checked_before_any_change(self):
        self.copy_to_sd()
        self.add_known(self.sd, 'c' * 32, self.installed_cksums())
        self.write_known_list(self.sd, ['c' * 32])
        (self.sd / 'known-builds').write_text('d' * 32 + '\n')
        self.assertIn('Known build list differs', self.run_sd('install', False).stderr)
        self.assert_base()
        self.write_known_list(self.sd, ['c' * 32, 'e' * 32])
        self.assertIn('Known build checksum missing', self.run_sd('install', False).stderr)
        self.write_known_list(self.sd, ['a' * 32])
        self.assertIn('repeats this build', self.run_sd('install', False).stderr)
        self.assert_base()


class SdPackageTest(SdFixture):
    def setUp(self):
        super().setUp()
        self.write_sums(self.bundle)
        output = self.root / 'build/p5092-native-wireless-mib'
        for name, value in (('SOURCE', self.bundle), ('OUTPUT', output), ('HISTORY', self.root / 'build/mib-history')):
            patcher = patch.object(package_mib, name, value)
            patcher.start()
            self.addCleanup(patcher.stop)
        self.output = output

    @staticmethod
    def write_sums(bundle):
        (bundle / 'SHA256SUMS').write_text(''.join(
            hashlib.sha256(p.read_bytes()).hexdigest() + '  ' + p.name + '\n'
            for p in sorted(bundle.iterdir()) if p.name != 'SHA256SUMS'))

    def test_layout_zip_and_payload(self):
        known = package_mib.package(self.bundle, self.output)
        self.assertEqual(known, [])
        self.assertEqual([path.name for path in self.output.iterdir()], ['mod'])
        mod = self.output / 'mod'
        self.assertEqual({path.name for path in mod.iterdir()},
                         {'custom.sh', 'command.sh', 'mhi2q-evo', 'mhi2q-evo-logs'})
        self.assertEqual((mod / 'custom.sh').read_bytes(), (MIB / 'custom.sh').read_bytes())
        self.assertIn(b'mhi2q_evo_gem.sh" install', (mod / 'custom.sh').read_bytes())
        self.assertTrue((mod / 'mhi2q-evo-logs/README.txt').is_file())
        self.assertTrue((mod / 'mhi2q-evo/install_native_wireless.sh').is_file())
        self.assertTrue((mod / 'mhi2q-evo/mhi2q_evo_gem.sh').is_file())
        self.assertFalse((mod / 'mhi2q-evo/known-builds').exists())
        with zipfile.ZipFile(self.output.with_suffix('.zip')) as archive:
            self.assertFalse([n for n in archive.namelist() if '/._' in n or n.startswith('._')])
            self.assertIn('mod/mhi2q-evo-logs/', archive.namelist())
        self.assertTrue((package_mib.HISTORY / ('a' * 32 + '.json')).is_file())
        (self.output / 'mod/custom.sh').write_text('changed')
        with self.assertRaisesRegex(ValueError, 'differs'):
            package_mib.verify_package(self.output, self.bundle)

    def test_fat_names_and_links_are_refused(self):
        folder = self.root / 'fat'
        folder.mkdir()
        (folder / '._custom.sh').write_text('x')
        with self.assertRaisesRegex(ValueError, 'FAT-safe'):
            package_mib.check_fat(folder)
        (folder / '._custom.sh').unlink()
        (folder / 'link').symlink_to(folder)
        with self.assertRaisesRegex(ValueError, 'symlink'):
            package_mib.check_fat(folder)
        (folder / 'link').unlink()
        (folder / 'A.txt').write_text('x')
        (folder / 'sub').mkdir()
        (folder / 'sub/a.TXT').write_text('x')
        package_mib.check_fat(folder)

    def test_end_to_end_update_from_sd_over_ssh_installed_build(self):
        # An earlier build installed over SSH, then recorded as an update base.
        self.run_action('install')
        for path in list(self.bundle.glob('readback.*')) + [self.bundle / 'target-before.txt']:
            path.unlink()
        old_bundle = self.root / 'old-bundle'
        shutil.copytree(self.bundle, old_bundle)
        package_mib.record(old_bundle)
        self.make_fresh(self.bundle)
        self.write_sums(self.bundle)
        known = package_mib.package(self.bundle, self.output)
        self.assertEqual([entry['id'] for entry in known], ['a' * 32])
        self.copy_to_sd(self.output / 'mod/mhi2q-evo')
        self.assertIn('STATE update', self.run_sd('check').stdout)
        self.run_sd('install')
        self.assert_installed_from(self.bundle)
        single.verify_report(self.sd / 'readback.report', 'install', self.sd, crc_text)
        self.run_sd('restore')
        self.assert_base()


class ContractTest(unittest.TestCase):
    def test_pre_media_contract_adds_only_pinned_factory_configuration(self):
        import tempfile
        from media_preload_bundle import STOCK_CKSUM
        with tempfile.TemporaryDirectory() as folder:
            old, new = Path(folder) / 'old', Path(folder) / 'new'
            old.mkdir()
            new.mkdir()
            (old / 'profile-targets.txt').write_bytes(history.pre_media_contract())
            (new / 'profile-targets.txt').write_bytes(single.contract_bytes(single.FACTORY_CKSUMS))
            single.validate_update_contract(old, new)
            self.assertEqual(single.previous_cksum(old, 'medialauncher.json', crc_text),
                             (STOCK_CKSUM + '\n').encode())
            self.assertEqual(single.previous_cksum(old, 'libcarplay_media.so', crc_text), b'absent\n')
            changed = dict(single.FACTORY_CKSUMS, **{'medialauncher.json': '1 1'})
            (new / 'profile-targets.txt').write_bytes(single.contract_bytes(changed))
            with self.assertRaisesRegex(ValueError, 'must be absent'):
                single.validate_update_contract(old, new)

    def test_update_from_earlier_contracts_adds_menu_and_drops_untouched_files(self):
        import tempfile
        with tempfile.TemporaryDirectory() as folder:
            old, new = Path(folder) / 'old', Path(folder) / 'new'
            old.mkdir()
            new.mkdir()
            (old / 'profile-targets.txt').write_bytes(history.contract_bytes(history.FACTORY_TARGETS))
            (new / 'profile-targets.txt').write_bytes(single.contract_bytes({}))
            single.validate_update_contract(old, new)
            (new / 'profile-targets.txt').write_bytes(single.contract_bytes({'mhi2q_evo.esd': '1 1'}))
            with self.assertRaisesRegex(ValueError, 'must be absent'):
                single.validate_update_contract(old, new)

    def test_known_build_history_keeps_only_current_targets(self):
        import json
        import tempfile
        with tempfile.TemporaryDirectory() as folder:
            records = Path(folder)
            names = [name for name, _, _ in history.MENU_V1_TARGETS]
            (records / ('c' * 32 + '.json')).write_text(json.dumps({
                'id': 'c' * 32, 'recorded': '2026-12-01', 'cksums': {name: '1 1\n' for name in names}}))
            (records / ('d' * 32 + '.json')).write_text(json.dumps({
                'id': 'd' * 32, 'recorded': '2026-12-02', 'cksums': {'si_loader_launcher': '1 1\n'}}))
            with patch.object(package_mib, 'HISTORY', records):
                known = package_mib.known_builds('a' * 32)
            self.assertEqual([entry['id'] for entry in known], ['c' * 32])
            self.assertEqual(set(known[0]['cksums']), {name for name, _, _ in single.TARGETS})


class MenuScriptTest(unittest.TestCase):
    FORBIDDEN = re.compile(r'(^|[\s;&|({`])(printf|mkdir|dirname|cmp|cksum)(\s|$|;)')

    def test_hu_scripts_avoid_unavailable_commands(self):
        for path in sorted(MIB.glob('*.sh')) + [INSTALLER]:
            for number, line in enumerate(path.read_text().splitlines(), 1):
                code = line.split('#', 1)[0] if not line.lstrip().startswith('#') else ''
                self.assertIsNone(self.FORBIDDEN.search(code), '%s:%d: %s' % (path.name, number, line))

    def test_collect_list_matches_host_collection(self):
        import native_wireless_deploy
        text = (MIB / 'mhi2q_evo_gem.sh').read_text()
        listed = re.search(r'^LOGS="([^"]*)"', text, re.M).group(1).split()
        self.assertEqual(tuple(listed), native_wireless_deploy.LOGS)

    def test_esd_entries_run_installed_menu_scripts(self):
        text = (MIB / 'mhi2q_evo.esd').read_text()
        self.assertIn('\nscreen MHI2Q-EVO main\n', text)
        installed = {target for _, target, _ in single.MENU_TARGETS}
        paths = re.findall(r'value\s+sys 1 0x0100 "([^"]+)"', text)
        self.assertEqual(len(paths), 4)
        for path in paths:
            self.assertTrue(path.startswith('/net/mmx/'), path)
            self.assertIn(path[len('/net/mmx'):], installed)
            wrapper = (MIB / Path(path).name).read_text()
            action = Path(path).stem.rpartition('_')[2]
            self.assertIn('exec /bin/sh /net/mmx' + single.HOOK_TARGET + 'mhi2q_evo_gem.sh ' + action + '\n', wrapper)
        self.assertIn(('mhi2q_evo.esd', single.ENGDEFS_TARGET + 'mhi2q_evo.esd', '644'), single.TARGETS)
        for name, target, mode in single.MENU_TARGETS:
            self.assertTrue((MIB / name).is_file() or name == single.BUILD_ID, name)

    def test_command_forwarder(self):
        folder = Path(self.tmp())
        shutil.copyfile(MIB / 'command.sh', folder / 'command.sh')
        (folder / 'custom.sh').write_text('echo "custom $*"\n')
        result = subprocess.run(['sh', str(folder / 'command.sh'), 'x'], capture_output=True, text=True)
        self.assertEqual(result.stdout, 'custom x\n')
        result = subprocess.run(['sh', '-c', '. "$1"', 'launcher', str(folder / 'command.sh')],
                                capture_output=True, text=True)
        self.assertEqual((result.returncode, result.stdout), (0, ''))

    def tmp(self):
        import tempfile
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        return folder.name

    def gem(self, root, location):
        """Install mhi2q_evo_gem.sh with absolute HU paths moved under root."""
        text = re.sub(r'(?<=[\s"=:])(/net/mmx/mnt/|/mnt/|/fs/|/tmp/)', lambda m: str(root) + m.group(1),
                      (MIB / 'mhi2q_evo_gem.sh').read_text())
        location.mkdir(parents=True, exist_ok=True)
        (location / 'mhi2q_evo_gem.sh').write_text(text)
        return location / 'mhi2q_evo_gem.sh'

    def unit(self):
        root = Path(self.tmp())
        (root / 'mnt/app/eso/hmi/lsd').mkdir(parents=True)
        (root / 'tmp').mkdir()
        bundle = root / 'fs/sda0/mod/mhi2q-evo'
        bundle.mkdir(parents=True)
        (root / 'fs/sda0/mod/mhi2q-evo-logs').mkdir()
        (bundle / 'install_native_wireless.sh').write_text(
            'echo "STUB $1"\n[ "$1" = check ] || echo report > "${0%/*}/readback.report"\n')
        (bundle / 'mhi2q_evo.build').write_text('abc 2026-12-04 build 12345678\n')
        return root, bundle

    def run_gem(self, script, action):
        return subprocess.run(['sh', str(script), action], capture_output=True, text=True)

    def test_menu_finds_sd_bundle_and_keeps_logs(self):
        root, bundle = self.unit()
        logs = root / 'fs/sda0/mod/mhi2q-evo-logs'
        script = self.gem(root, root / 'mnt/app/root/hooks')
        (root / 'mnt/app/root/hooks/mhi2q_evo.build').write_text('old 2026-11-01 build 87654321\n')
        result = self.run_gem(script, 'status')
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertIn('Installed build: old 2026-11-01', result.stdout)
        self.assertIn('SD build: abc 2026-12-04', result.stdout)
        self.assertIn('STUB check', result.stdout)
        self.assertEqual(list(logs.iterdir()), [])
        result = self.run_gem(script, 'install')
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertIn('STUB install', result.stdout)
        names = sorted(p.name for p in logs.iterdir())
        self.assertEqual(len(names), 2, names)
        self.assertTrue(names[0].endswith('-install-report.txt') or names[1].endswith('-install-report.txt'))
        (root / 'tmp/carplay-manager.log').write_text('manager')
        (root / 'tmp/carplay-manager.log.1').write_text('rotated')
        (root / 'tmp/unrelated.log').write_text('other')
        result = self.run_gem(script, 'collect')
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertIn('Saved 2 logs', result.stdout)
        collected = sorted(p.name.split('-', 2)[2] for p in logs.iterdir() if 'install' not in p.name)
        self.assertEqual(collected, ['carplay-manager.log', 'carplay-manager.log.1', 'native-system.log'])

    def test_sd_package_runs_its_own_bundle(self):
        root, bundle = self.unit()
        script = self.gem(root, bundle)
        result = self.run_gem(script, 'restore')
        self.assertEqual(result.returncode, 0, result.stdout)
        self.assertIn('Installed build: none', result.stdout)
        self.assertIn('STUB restore', result.stdout)

    def test_missing_card_content_is_reported(self):
        root = Path(self.tmp())
        (root / 'mnt/app/eso/hmi/lsd').mkdir(parents=True)
        script = self.gem(root, root / 'mnt/app/root/hooks')
        for action in ('status', 'install', 'collect'):
            result = self.run_gem(script, action)
            self.assertEqual(result.returncode, 1, action)
            self.assertIn('Copy the package', result.stdout)
        self.assertEqual(self.run_gem(script, 'reboot').returncode, 2)


if __name__ == '__main__':
    unittest.main()
