"""Run the complete single-profile transaction on a local fake filesystem only."""
import hashlib
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
import single_profile_bundle as single
import single_profile_history as history


def crc(path):
    return subprocess.check_output(['cksum'], input=path.read_bytes())


class SingleProfileTest(unittest.TestCase):
    FACTORY = ('si_loader_launcher', 'bt_loader_launcher', 'smartphone_integrator.json', 'dsistartup.json')

    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.hooks = self.root / 'mnt/app/root/hooks'
        self.hooks.mkdir(parents=True)
        # SSH uploads stage the bundle in the hooks directory (readback links).
        self.bundle = self.hooks / 'p5092-native-wireless'
        self.bundle.mkdir()
        (self.root / 'tmp').mkdir()
        (self.root / 'mnt/persist').mkdir(parents=True)
        self.targets = []
        # Factory state: restore returns these files and removes every other target.
        self.originals = {}
        # The unit before the first installation: the factory state.
        self.initial = {}
        for name, target, permissions in single.TARGETS:
            path = self.root / target.lstrip('/')
            path.parent.mkdir(parents=True, exist_ok=True)
            self.targets.append((name, path, permissions))
            (self.bundle / name).write_bytes(('new-profile:' + name).encode())
            if name in self.FACTORY or name.startswith('pf.'):
                data = ('factory:' + name).encode()
                self.originals[name] = data
                self.initial[name] = data
            if name in self.initial:
                path.write_bytes(self.initial[name])
        verifier = self.bundle / 'si_loader_launcher'
        verifier.write_text('#!/bin/sh\n[ "$1" = --cksum ] || exit 2\ncksum < "$2"\n')
        verifier.chmod(0o755)
        for name, target in (('pc', self.root / 'mnt/app/eso/bin/apps/pc'),
                             ('uaputl', self.root / 'mnt/app/armle/sbin/uaputl')):
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(b'stock reader:' + name.encode())
            target.chmod(0o755)
            (self.bundle / (name + '.stock.cksum')).write_bytes(crc(target))
        (self.bundle / 'single-profile').write_bytes(single.PROFILE)
        (self.bundle / 'transaction-token').write_text('a' * 32 + '\n')
        self.fake_targets = tuple((name, str(target), mode) for name, target, mode in self.targets)
        # The bundle carries only the factory checksums, never factory files.
        (self.bundle / 'profile-targets.txt').write_text(''.join(
            '|'.join(row + (single.cksum(self.originals[row[0]]) if row[0] in self.originals else 'absent',)) + '\n'
            for row in self.fake_targets))
        self.framework = self.root / 'framework.json'
        self.framework.write_bytes(b'unchanged stock framework')
        (self.bundle / 'framework.json.stock.cksum').write_bytes(crc(self.framework))
        for path in list(self.bundle.iterdir()):
            if not path.name.endswith('.cksum'):
                (self.bundle / (path.name + '.cksum')).write_bytes(crc(path))
        pfctl = self.root / 'mnt/app/armle/sbin/pfctl'
        pfctl.parent.mkdir(parents=True, exist_ok=True)
        pfctl.write_text('#!/bin/sh\nexit 0\n')
        pfctl.chmod(0o755)
        alias = self.root / 'eso/bin'
        alias.mkdir(parents=True)
        (alias / 'apps').symlink_to(self.root / 'mnt/app/eso/bin/apps', target_is_directory=True)
        source = (ROOT / 'deploy/native_wireless/install_native_wireless.sh').read_text()
        source = source.replace('/mnt/', str(self.root / 'mnt') + '/')
        source = source.replace('/net/mmx/mnt/', str(self.root / 'net/mmx/mnt') + '/')
        source = source.replace('/tmp/', str(self.root / 'tmp') + '/')
        source = source.replace('/dev/eso/', str(self.root / 'dev/eso') + '/')
        source = source.replace('/etc/eso/production/framework.json', str(self.framework))
        source = source.replace(' /eso/bin/apps/', ' ' + str(alias / 'apps') + '/')
        source = source.replace(' /etc/eso/production/smartphone_integrator.json', ' ' + str(self.root / 'mnt/system/etc/eso/production/smartphone_integrator.json'))
        self.script = self.bundle / 'install_native_wireless.sh'
        self.script.write_text(source.replace('set -eu\n', 'set -eu\nmount() { :; }\n', 1))

    def test_bundle_carries_factory_checksums_only(self):
        base = self.root / 'build/native-wireless-recovery'
        base.mkdir(parents=True)
        files = {}
        for name, target, _ in single.TARGETS:
            if name in ('si_loader_launcher', 'bt_loader_launcher', 'pf.conf'):
                (base / name).write_bytes(b'factory ' + name.encode())
                files[target] = name
        stock = {name: single.cksum(b'factory ' + name.encode())
                 for name in ('si_loader_launcher', 'bt_loader_launcher')}
        with patch('native_wireless_recovery.verify', return_value={'targets': {
                target: name for target, name in files.items() if name != 'pf.conf'}}), \
                patch.dict(single.FACTORY_CKSUMS, stock):
            factory = single.factory(self.root)
            self.assertEqual(factory, single.FACTORY_CKSUMS)
            with patch.dict(single.FACTORY_CKSUMS, {'bt_loader_launcher': '1 1'}):
                with self.assertRaisesRegex(ValueError, 'differs from its factory checksum'):
                    single.factory(self.root)
        self.assertEqual(set(factory), {'si_loader_launcher', 'bt_loader_launcher', 'smartphone_integrator.json',
                                        'dsistartup.json', 'pf.conf', 'pf.ecm0.conf', 'pf.mlan0.conf', 'pf.ppp0.conf'})
        self.assertNotIn('carplay_hook.jar', factory)
        sources = {
            'smartphone_integrator.original': base / 'si_loader_launcher',
            'btstack.original': base / 'bt_loader_launcher',
            'pf.conf': base / 'pf.conf', 'pf.conf.original': base / 'pf.conf',
        }
        single.augment(sources, self.root)
        self.assertFalse([name for name in sources if name.endswith('.original')])
        stage = self.root / 'stage'
        stage.mkdir()
        single.write_contract(stage, factory)
        self.assertEqual([path.name for path in stage.iterdir()], ['profile-targets.txt'])
        self.assertIn('carplay_hook.jar', single.factory_absent(stage))
        self.assertEqual(single.factory_cksums(stage), factory)
        self.assertEqual(single.removed_on_install(stage), set())
        contract = (stage / 'profile-targets.txt').read_text().splitlines()
        self.assertEqual(len(contract), len(single.TARGETS))
        self.assertIn('carplay_hook.jar|/mnt/app/eso/hmi/lsd/jars/carplay_hook.jar|644|absent', contract)
        self.assertIn('pf.conf|/mnt/system/etc/pf.conf|644|' + factory['pf.conf'], contract)

    def test_profile_lists_only_installed_files(self):
        names = {name for name, _, _ in single.TARGETS}
        for name in ('libcarplay_hook.so', 'carplay_startup.sh', 'carplay_processes.sh',
                     'carplay_cleanup.sh', 'flag_atlas.rgba', 'si_wireless.enabled'):
            self.assertNotIn(name, names)

    def test_contract_rejects_rows_that_differ(self):
        stage = self.root / 'stage'
        stage.mkdir()
        single.write_contract(stage, {'pf.conf': '123 456'})
        contract = stage / 'profile-targets.txt'
        good = contract.read_text()
        self.assertEqual(single.retained_targets(stage), single.TARGETS)
        for bad in (good.replace('|absent\n', '|missing\n', 1),
                    good.replace('|123 456\n', '|123\n'),
                    good.replace('carplay_manager|755', 'carplay_manager|644'),
                    ''.join(good.splitlines(True)[1:])):
            contract.write_text(bad)
            with self.assertRaisesRegex(ValueError, 'Unsupported native SI target contract'):
                single.contract_rows(stage)

    def test_installer_rejects_an_invalid_factory_column(self):
        contract = self.bundle / 'profile-targets.txt'
        contract.write_text(contract.read_text().replace('|absent\n', '|original\n', 1))
        (self.bundle / 'profile-targets.txt.cksum').write_bytes(crc(contract))
        self.assertIn('Invalid factory state', self.run_action('install', False).stderr)
        self.assert_initial()

    def original(self, name):
        return Path(str(dict((n, t) for n, t, _ in self.targets)[name]) + '.original')

    def test_install_keeps_factory_copies_and_restore_uses_then_removes_them(self):
        self.run_action('install')
        for name, data in self.originals.items():
            self.assertEqual(self.original(name).read_bytes(), data, name)
        self.assertFalse(self.original('carplay_manager').exists())
        # An existing copy is never replaced by a later install.
        self.prepare_update()
        stamp = {name: self.original(name).stat().st_mtime_ns for name in self.originals}
        self.run_action('install')
        self.assertEqual({name: self.original(name).stat().st_mtime_ns for name in self.originals}, stamp)
        self.run_action('restore')
        self.assert_base()
        for name in self.originals:
            self.assertFalse(self.original(name).exists(), name)

    def test_missing_copy_of_a_replaced_file_stops_before_any_change(self):
        self.run_action('install')
        self.original('pf.conf').unlink()
        before = {name: target.read_bytes() for name, target, _ in self.targets}
        for action in ('install', 'restore'):
            result = self.run_action(action, False)
            self.assertIn('No factory copy of', result.stderr)
            self.assertEqual({name: target.read_bytes() for name, target, _ in self.targets}, before)

    def test_foreign_copy_stops_before_any_change(self):
        self.original('pf.conf').write_bytes(b'not the factory policy')
        self.assertIn('Factory copy differs', self.run_action('install', False).stderr)
        self.assert_initial()

    def test_luka_dev_unit_is_rejected_before_any_change(self):
        # Only the factory state, this payload or a verified previous build is accepted.
        for name in ('carplay_hook.jar', 'carplay_manager'):
            target = dict((n, t) for n, t, _ in self.targets)[name]
            target.write_bytes(b'luka-dev ' + name.encode())
            self.initial[name] = b'luka-dev ' + name.encode()
        result = self.run_action('install', False)
        self.assertIn('Unknown target', result.stderr)
        self.assert_initial()

    def test_factory_unit_installs_and_restores_the_factory_state(self):
        self.run_action('install')
        self.assert_installed()
        self.verify_readback('install')
        self.run_action('restore')
        self.assert_base()
        self.assertFalse((self.root / 'mnt/app/eso/hmi/lsd/jars/carplay_hook.jar').exists())
        self.verify_readback('restore')

    def current_contract(self, **extra):
        factory = {name: single.cksum(data) for name, data in self.originals.items()}
        factory.update(extra)
        (self.bundle / 'profile-targets.txt').write_bytes(single.contract_bytes(factory))

    def test_update_from_earlier_contracts_records_removed_and_added_targets(self):
        old = self.root / 'old'
        old.mkdir()
        self.current_contract()
        for frozen in (history.PRE_ENABLE_REMOVAL_TARGETS, history.PRE_FACTORY_TARGETS,
                       history.FACTORY_TARGETS, history.MENU_V1_TARGETS):
            (old / 'profile-targets.txt').write_bytes(history.contract_bytes(frozen))
            (old / 'carplay_manager').write_bytes(b'old manager')
            self.assertEqual(single.previous_cksum(old, 'carplay_manager', lambda data: data), b'old manager')
            # Files earlier builds listed and this profile does not are left alone.
            single.validate_update_contract(old, self.bundle)
        (old / 'profile-targets.txt').write_bytes(history.contract_bytes(history.PRE_AUDIO_TARGETS))
        self.assertEqual(single.previous_cksum(old, 'carplay_audio_service', crc), b'absent\n')
        self.current_contract(carplay_audio_service='1 1')
        with self.assertRaisesRegex(ValueError, 'Added target baseline must be absent: carplay_audio_service'):
            single.validate_update_contract(old, self.bundle)

    def test_marker_bundle_of_an_earlier_build_stays_readable(self):
        # Earlier builds had three columns and marker files.
        old = self.root / 'old'
        old.mkdir()
        (old / 'profile-targets.txt').write_bytes(history.contract_bytes(history.MENU_V1_TARGETS))
        retired = ('libcarplay_hook.so', 'carplay_startup.sh', 'carplay_processes.sh',
                   'carplay_cleanup.sh', 'flag_atlas.rgba')
        for name in retired:
            (old / (name + '.retired')).write_bytes(b'absent\n')
        (old / 'carplay_hook.jar.absent').write_bytes(b'absent\n')
        self.assertEqual(single.retained_targets(old), history.MENU_V1_TARGETS)
        self.assertEqual(single.removed_on_install(old), set(retired))
        self.assertEqual(single.factory_absent(old), {'carplay_hook.jar'})
        self.current_contract()
        single.validate_update_contract(old, self.bundle)

    ENTRY = ('si_loader_launcher', 'bt_loader_launcher', 'carplay_hook.jar',
             'smartphone_integrator.json', 'dsistartup.json')

    def commit_order(self, action):
        """Targets in the order the installer replaces or removes them."""
        log = self.root / 'commit-order'
        log.write_text('')
        inject = ('mv() { echo "${3:-}" >> "' + str(log) + '"; command mv "$@"; }\n'
                  'rm() { [ "$1" != -f ] || [ "$#" != 2 ] || echo "$2" >> "' + str(log) + '"; command rm "$@"; }\n')
        original = self.script.read_text()
        self.script.write_text(original.replace('mount() { :; }\n', 'mount() { :; }\n' + inject))
        try:
            self.run_action(action)
        finally:
            self.script.write_text(original)
        names = {str(target): name for name, target, _ in self.targets}
        return [names[line] for line in log.read_text().splitlines() if line in names]

    def test_install_commits_entry_points_last_and_restore_first(self):
        # Without enable files, a launcher runs the hook as soon as it is installed:
        # entry points switch over only around a complete set of the other targets.
        order = self.commit_order('install')
        self.assertEqual(len(order), len(self.targets))
        self.assertEqual(set(order[-len(self.ENTRY):]), set(self.ENTRY))
        order = self.commit_order('restore')
        self.assertEqual(len(order), len(self.targets))
        self.assertEqual(set(order[:len(self.ENTRY)]), set(self.ENTRY))
        self.assert_base()

    def test_earlier_enable_files_are_removed_and_never_installed(self):
        for name, _, _ in history.ENABLE_FILES:
            (self.hooks / name).write_bytes(b'left by an earlier build\n')
        self.run_action('install')
        for name, _, _ in history.ENABLE_FILES:
            self.assertFalse((self.hooks / name).exists(), name)
        self.verify_readback('install')
        (self.hooks / 'bt_loader_probe.arm').write_bytes(b'left by an earlier build\n')
        self.run_action('restore')
        self.assertFalse((self.hooks / 'bt_loader_probe.arm').exists())
        self.assert_base()

    def run_action(self, action, success=True):
        result = subprocess.run(['sh', str(self.script), action], capture_output=True, text=True)
        if success:
            self.assertEqual(result.returncode, 0, result.stderr)
        else:
            self.assertNotEqual(result.returncode, 0)
        return result

    def verify_readback(self, mode):
        # The installed proof stays on the target filesystem until the legacy
        # SCP sender dereferences each proof link into the receiving directory.
        proof = self.root / 'download'
        proof.mkdir(exist_ok=True)
        for path in proof.iterdir():
            path.unlink()
        for path in self.bundle.glob('readback.*'):
            (proof / path.name).write_bytes(path.read_bytes())
        with patch.object(single, 'TARGETS', self.fake_targets):
            single.verify_readback(proof, mode, self.bundle,
                                   lambda p: hashlib.sha256(p.read_bytes()).hexdigest())

    def test_stock_wifi_reader_mismatch_precedes_install_state_changes(self):
        reader = self.root / 'mnt/app/eso/bin/apps/pc'
        reader.write_bytes(b'unknown password reader')
        self.run_action('install', False)
        self.assert_initial()
        self.assertFalse((self.hooks / 'carplay-manager.install-lock').exists())
        self.assertFalse((self.root / 'tmp/carplay_video_auto.install-lock').exists())
        self.run_action('restore')
        self.assert_base()

    def test_install_and_restore_leave_pairing_state_untouched(self):
        identity = self.root / 'mnt/persist/wcp-receiver.identity'
        peer = self.root / 'mnt/persist/wcp-receiver.peer'
        identity.write_bytes(b'existing unit identity, independent of this build')
        peer.write_bytes(b'existing paired phone')
        for mode in ('install', 'restore'):
            self.run_action(mode)
            self.assertEqual(identity.read_bytes(), b'existing unit identity, independent of this build')
            self.assertEqual(peer.read_bytes(), b'existing paired phone')
            self.assertFalse((self.bundle / 'identity.bin').exists())
            self.assertFalse((self.bundle / 'readback.identity.bin').exists())

    def test_audio_service_full_install_readback_and_restore(self):
        self.assertIn(('carplay_audio_service', '/mnt/app/root/hooks/carplay_audio_service', '755'),
                      single.TARGETS)
        target = self.hooks / 'carplay_audio_service'
        self.run_action('install')
        self.assertEqual(target.read_bytes(), (self.bundle / 'carplay_audio_service').read_bytes())
        self.assertEqual(target.stat().st_mode & 0o777, 0o755)
        proof = self.bundle / 'readback.carplay_audio_service'
        self.assertTrue(proof.is_symlink())
        self.assertEqual(proof.readlink(), target)
        original = target.read_bytes()
        proof.write_bytes(b'corrupt installed audio')
        with self.assertRaisesRegex(ValueError, 'installed readback differs: carplay_audio_service'):
            self.verify_readback('install')
        target.write_bytes(original)
        self.verify_readback('install')
        self.run_action('restore')
        self.assertFalse(target.exists())
        self.assertEqual((self.bundle / 'readback.carplay_audio_service.absent').read_bytes(), b'absent\n')
        self.verify_readback('restore')

    def test_install_proof_does_not_copy_payloads(self):
        source = self.script.read_text().replace(
            'mount() { :; }\n',
            'mount() { :; }\ncp() { case "$*" in *readback.*) return 1;; esac; command cp "$@"; }\n')
        self.script.write_text(source)
        self.run_action('install')
        self.verify_readback('install')
        self.run_action('restore')
        self.verify_readback('restore')

    def test_legacy_scp_downloads_regular_files_from_proof_links(self):
        self.run_action('install')
        # Dispatch the SCP sender locally without opening an SSH connection.
        local_peer = self.root / 'local-peer.sh'
        local_peer.write_text('#!/bin/sh\nwhile [ "$#" -gt 1 ]; do shift; done\nexec sh -c "$1"\n')
        local_peer.chmod(0o755)
        proof = self.root / 'scp-download'
        proof.mkdir()
        subprocess.run(['scp', '-O', '-S', str(local_peer), '-r',
                        'fixture:' + str(self.bundle / 'readback.*'), str(proof)],
                       check=True, timeout=10)
        with patch.object(single, 'TARGETS', self.fake_targets):
            def sha(path):
                self.assertFalse(path.is_symlink())
                return hashlib.sha256(path.read_bytes()).hexdigest()
            single.verify_readback(proof, 'install', self.bundle, sha)

    def test_link_failure_stops_before_replacement(self):
        self.script.write_text(self.script.read_text().replace(
            'mount() { :; }\n', 'mount() { :; }\nln() { return 1; }\n'))
        result = self.run_action('install', False)
        self.assertIn('Cannot stage readback link', result.stderr)
        self.assert_initial()
        self.assertFalse((self.hooks / 'carplay-manager.install-lock').exists())

    def test_audio_service_partial_replacement_rolls_back_and_releases_locks(self):
        marker = self.root / 'fail-audio-once'
        marker.touch()
        target = str(self.hooks / 'carplay_audio_service')
        inject = ('mv() { if [ -f "' + str(marker) + '" ] && [ "${3:-}" = "' + target + '" ]; then '
                  'command mv "$@"; rm -f "' + str(marker) + '"; return 1; fi; command mv "$@"; }\n')
        self.script.write_text(self.script.read_text().replace('mount() { :; }\n',
                                                              'mount() { :; }\n' + inject))
        self.run_action('install', False)
        self.assertFalse(marker.exists())
        self.assert_base()
        self.assertFalse((self.root / 'tmp/carplay_video_auto.install-lock').exists())

    def assert_base(self):
        """The factory state."""
        for name, target, permissions in self.targets:
            if name in self.originals:
                self.assertEqual(target.read_bytes(), self.originals[name], name)
            else:
                self.assertFalse(target.exists(), name)

    def assert_state(self, state):
        for name, target, permissions in self.targets:
            if state[name] is None:
                self.assertFalse(target.exists(), name)
            else:
                self.assertEqual(target.read_bytes(), state[name], name)

    def assert_initial(self):
        """The untouched luka-dev unit."""
        for name, target, permissions in self.targets:
            if name in self.initial:
                self.assertEqual(target.read_bytes(), self.initial[name], name)
            else:
                self.assertFalse(target.exists(), name)

    def assert_installed(self):
        for name, target, permissions in self.targets:
            self.assertEqual(target.read_bytes(), (self.bundle / name).read_bytes(), name)

    def prepare_update(self):
        self.run_action('install')
        old = {}
        for name, target, _ in self.targets:
            old[name] = target.read_bytes()
            (self.bundle / (name + '.previous.cksum')).write_bytes(crc(target))
            payload = self.bundle / name
            if name == 'si_loader_launcher':
                payload.write_bytes(payload.read_bytes() + b'# fresh build\n')
            else:
                payload.write_bytes(b'fresh-build:' + name.encode())
            (self.bundle / (name + '.cksum')).write_bytes(crc(payload))
        (self.bundle / 'previous-profile').write_bytes(single.PROFILE)
        (self.bundle / 'previous-profile.cksum').write_bytes(crc(self.bundle / 'previous-profile'))
        return old

    def test_update_accepts_verified_previous_build_and_installs_full_fresh_profile(self):
        old = self.prepare_update()
        self.run_action('install')
        for name, target, _ in self.targets:
            self.assertNotEqual(target.read_bytes(), old[name], name)
        self.assert_installed()
        self.verify_readback('install')
        self.run_action('restore')
        self.assert_base()

    def test_update_accepts_target_the_previous_build_lacked(self):
        self.prepare_update()
        audio = self.hooks / 'carplay_audio_service'
        audio.unlink()
        (self.bundle / 'carplay_audio_service.previous.cksum').write_bytes(b'absent\n')
        self.run_action('install')
        self.assertEqual(audio.read_bytes(), (self.bundle / 'carplay_audio_service').read_bytes())
        self.run_action('restore')
        self.assert_base()

    def test_update_without_previous_contract_still_rejects_unknown_build(self):
        old = self.prepare_update()
        (self.bundle / 'previous-profile').unlink()
        self.run_action('install', False)
        self.assert_state(old)

    def test_update_rejects_foreign_bytes_or_missing_previous_checksum(self):
        old = self.prepare_update()
        target = self.hooks / 'carplay_manager'
        target.write_bytes(b'foreign manager')
        self.run_action('install', False)
        self.assertEqual(target.read_bytes(), b'foreign manager')
        self.assertEqual(self.targets[0][1].read_bytes(), old[self.targets[0][0]])
        target.write_bytes(old['carplay_manager'])
        (self.bundle / 'carplay_manager.previous.cksum').unlink()
        self.run_action('install', False)
        self.assert_state(old)

    def test_update_pf_preflight_failure_leaves_previous_build_intact(self):
        old = self.prepare_update()
        (self.root / 'mnt/app/armle/sbin/pfctl').write_text('#!/bin/sh\nexit 1\n')
        self.run_action('install', False)
        self.assert_state(old)

    def test_update_partial_commit_can_restore_the_complete_reviewed_base(self):
        self.prepare_update()
        self.test_partial_commit_rolls_back_complete_base()

    def test_complete_install_and_restore_remove_all_nonbase_dependencies(self):
        self.run_action('install')
        self.assert_installed()
        self.verify_readback('install')
        self.assertEqual(self.framework.read_bytes(), b'unchanged stock framework')
        self.run_action('restore')
        self.assert_base()
        self.verify_readback('restore')
        self.assertFalse((self.root / 'mnt/persist/wcp-receiver.identity').exists())
        self.assertFalse(list(self.root.rglob('*.native-new.*')))
        self.assertFalse((self.root / 'tmp/carplay_video_auto.install-lock').exists())

    def test_partial_commit_rolls_back_complete_base(self):
        marker = self.root / 'fail-once'
        marker.write_bytes(b'fail')
        target = str(self.hooks / 'carplay_manager')
        inject = 'mv() { if [ -f "' + str(marker) + '" ] && [ "${3:-}" = "' + target + '" ]; then command mv "$@"; rm -f "' + str(marker) + '"; return 1; fi; command mv "$@"; }\n'
        self.script.write_text(self.script.read_text().replace('mount() { :; }\n', 'mount() { :; }\n' + inject))
        self.run_action('install', False)
        self.assertFalse(marker.exists(), 'Fault injection must execute after an actual replacement')
        self.assert_base()
        self.assertFalse((self.root / 'tmp/carplay_video_auto.install-lock').exists())

    def test_foreign_lock_and_unknown_bytes_never_replace_baseline(self):
        lock = self.root / 'tmp/carplay_video_auto.install-lock'
        lock.write_bytes(b'foreign')
        self.run_action('install', False)
        self.assertEqual(lock.read_bytes(), b'foreign')
        self.assert_initial()
        lock.unlink()
        (self.hooks / 'carplay_manager').write_bytes(b'unknown experiment')
        self.run_action('install', False)
        self.assertEqual((self.hooks / 'carplay_manager').read_bytes(), b'unknown experiment')
        self.assertEqual(self.targets[0][1].read_bytes(), self.originals[self.targets[0][0]])

    def test_pf_syntax_rejection_precedes_commit(self):
        validator = self.root / 'mnt/app/armle/sbin/pfctl'
        validator.write_text('#!/bin/sh\nexit 1\n')
        self.run_action('install', False)
        self.assert_initial()
        self.assertFalse((self.root / 'tmp/carplay_video_auto.install-lock').exists())

    def test_failed_rollback_retains_owned_locks_until_explicit_restore_resume(self):
        fail_commit = self.root / 'fail-commit'
        fail_rollback = self.root / 'fail-rollback'
        fail_commit.touch()
        fail_rollback.touch()
        # The last non-entry target fails after the PF profiles were replaced;
        # rollback then copies each factory PF back from its copy on the unit.
        targets = dict((n, t) for n, t, _ in self.targets)
        manager = str(targets[single.BUILD_ID])
        config_original = str(targets['pf.conf']) + '.original'
        inject = ('mv() { if [ -f "' + str(fail_commit) + '" ] && [ "${3:-}" = "' + manager + '" ]; then '
                  'command mv "$@"; rm -f "' + str(fail_commit) + '"; return 1; fi; command mv "$@"; }\n'
                  'cp() { if [ -f "' + str(fail_rollback) + '" ] && [ "$1" = "' + config_original + '" ]; then '
                  'case "$2" in *.native-recovery.*) rm -f "' + str(fail_rollback) + '"; return 1;; esac; fi; command cp "$@"; }\n')
        self.script.write_text(self.script.read_text().replace('mount() { :; }\n', 'mount() { :; }\n' + inject))
        self.run_action('install', False)
        self.assertFalse(fail_commit.exists())
        self.assertFalse(fail_rollback.exists())
        locks = [self.root / 'tmp/carplay_video_auto.install-lock',
                 self.root / 'mnt/app/eso/bin/apps/btstack.loader-lock',
                 self.hooks / 'carplay-manager.install-lock']
        for lock in locks:
            self.assertEqual(lock.read_bytes(), b'a' * 32 + b'\n')
        result = subprocess.run(['sh', str(self.script), 'restore', '--resume'], capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assert_base()
        self.assertFalse(any(lock.exists() for lock in locks))
        self.assertFalse(list(self.root.rglob('*.native-recovery.*')))

    def test_corrupt_payload_is_rejected_before_any_target_replacement(self):
        (self.bundle / 'carplay_video_service').write_bytes(b'corrupt')
        self.run_action('install', False)
        self.assert_initial()


if __name__ == '__main__':
    unittest.main()
