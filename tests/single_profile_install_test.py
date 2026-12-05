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
            if name not in single.RETIRED:
                (self.bundle / name).write_bytes(('new-profile:' + name).encode())
            if name in self.FACTORY or name.startswith('pf.'):
                data = ('factory:' + name).encode()
                (self.bundle / (name + '.original')).write_bytes(data)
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
        (self.bundle / 'profile-targets.txt').write_bytes(single.contract_bytes(
            self.fake_targets, {name for name, _, _ in self.targets if name not in self.originals}))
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

    def test_augment_restores_factory_files_and_retires_unused_files(self):
        base = self.root / 'build/native-wireless-recovery'
        base.mkdir(parents=True)
        factory = {}
        for name, target, _ in single.TARGETS:
            if name in ('smartphone_integrator.json', 'dsistartup.json') or name.startswith('pf.'):
                (base / name).write_bytes(b'factory ' + name.encode())
                factory[target] = name
        sources = {
            'smartphone_integrator.original': base / 'smartphone_integrator',
            'btstack.original': base / 'btstack',
            'carplay_hook.jar.original': base / 'luka-dev jar',
            'flag_atlas.rgba': base / 'luka-dev artwork',
        }
        with patch('native_wireless_recovery.verify', return_value={'targets': factory}):
            single.augment(sources, self.root)
        # No marker files: the contract carries the install action and factory state.
        self.assertFalse([name for name in sources if name.endswith(('.retired', '.absent'))])
        for name in single.RETIRED:
            self.assertNotIn(name, sources)
            self.assertNotIn(name + '.original', sources)
        self.assertNotIn('carplay_hook.jar.original', sources)
        self.assertEqual(sources['smartphone_integrator.json.original'], base / 'smartphone_integrator.json')
        self.assertEqual(sources['pf.conf.original'], base / 'pf.conf')
        stage = self.root / 'stage'
        stage.mkdir()
        for name, _, _ in single.TARGETS:
            if name + '.original' in sources:
                (stage / (name + '.original')).write_bytes(b'factory')
        single.write_contract(stage)
        # The listing shown before an upload comes from the contract alone.
        self.assertFalse(list(stage.glob('*.tsv')))
        rows = single.listing(stage, 'install').splitlines()
        self.assertEqual(rows[0], 'local_file\tdestination\tpurpose')
        self.assertIn('-\t/mnt/app/root/hooks/flag_atlas.rgba\tremove unused luka-dev file', rows)
        self.assertIn('mhi2q_evo.esd\t/mnt/app/eso/hmi/engdefs/mhi2q_evo.esd\t'
                      'GEM menu MHI2Q-EVO (status, install, restore, logs)', rows)
        rows = single.listing(stage, 'restore').splitlines()
        self.assertIn('-\t/mnt/app/eso/hmi/lsd/jars/carplay_hook.jar\t'
                      'remove file absent from the factory state', rows)
        self.assertIn('pf.conf.original\t/mnt/system/etc/pf.conf\trestore complete factory file', rows)
        self.assertEqual(len(rows), 1 + len(single.TARGETS))
        self.assertEqual(single.removed_on_install(stage), set(single.RETIRED))
        self.assertIn('carplay_hook.jar', single.factory_absent(stage))
        self.assertNotIn('pf.conf', single.factory_absent(stage))
        contract = (stage / 'profile-targets.txt').read_text().splitlines()
        self.assertIn('flag_atlas.rgba|/mnt/app/root/hooks/flag_atlas.rgba|644|remove|absent', contract)
        self.assertIn('pf.conf|/mnt/system/etc/pf.conf|644|install|original', contract)

    def test_contract_rejects_install_action_or_rows_that_differ(self):
        stage = self.root / 'stage'
        stage.mkdir()
        single.write_contract(stage)
        contract = stage / 'profile-targets.txt'
        good = contract.read_text()
        self.assertEqual(single.retained_targets(stage), single.TARGETS)
        for bad in (good.replace('flag_atlas.rgba|644|remove', 'flag_atlas.rgba|644|install'),
                    good.replace('carplay_manager|755|install|absent', 'carplay_manager|755|remove|absent'),
                    good.replace('|absent\n', '|missing\n', 1),
                    ''.join(good.splitlines(True)[1:])):
            contract.write_text(bad)
            with self.assertRaisesRegex(ValueError, 'Unsupported native SI target contract'):
                single.contract_rows(stage)

    def test_installer_stops_when_bundle_contradicts_contract(self):
        original = self.bundle / 'carplay_manager.original'
        original.write_bytes(b'unexpected')
        (self.bundle / 'carplay_manager.original.cksum').write_bytes(crc(original))
        self.assertIn('Unexpected original: carplay_manager', self.run_action('install', False).stderr)
        original.unlink()
        retired = self.bundle / 'flag_atlas.rgba'
        retired.write_bytes(b'luka-dev artwork')
        (self.bundle / 'flag_atlas.rgba.cksum').write_bytes(crc(retired))
        self.assertIn('Removed file present in payload: flag_atlas.rgba', self.run_action('install', False).stderr)
        retired.unlink()
        contract = self.bundle / 'profile-targets.txt'
        contract.write_text(contract.read_text().replace('|install|original\n', '|\n', 1))
        (self.bundle / 'profile-targets.txt.cksum').write_bytes(crc(contract))
        self.assertIn('Invalid install action', self.run_action('install', False).stderr)
        self.assert_initial()

    def test_luka_dev_unit_is_rejected_before_any_change(self):
        # Only the factory state, this payload or a verified previous build is accepted.
        for name in ('carplay_hook.jar', 'carplay_startup.sh'):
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

    def test_update_removes_luka_dev_files_an_earlier_build_kept(self):
        self.prepare_update()
        # Earlier builds installed the luka-dev wrapper bytes unchanged.
        wrapper = self.hooks / 'carplay_startup.sh'
        wrapper.write_bytes(b'luka-dev wrapper kept by the previous build')
        (self.bundle / 'carplay_startup.sh.previous.cksum').write_bytes(crc(wrapper))
        self.run_action('install')
        self.assertFalse(wrapper.exists())
        self.assert_installed()
        self.run_action('restore')
        self.assert_base()

    def test_update_from_earlier_contracts_records_removed_and_added_targets(self):
        old = self.root / 'old'
        old.mkdir()
        for frozen in (single.PRE_ENABLE_REMOVAL_TARGETS, single.PRE_FACTORY_TARGETS):
            (old / 'profile-targets.txt').write_bytes(single.contract_bytes(frozen))
            # The enable-file build removed the DIO library through a retirement marker.
            (old / 'libcarplay_hook.so.retired').write_bytes(b'absent\n')
            (old / 'carplay_manager').write_bytes(b'old manager')
            self.assertEqual(single.previous_cksum(old, 'libcarplay_hook.so', crc), b'absent\n')
            self.assertEqual(single.previous_cksum(old, 'carplay_manager', lambda data: data), b'old manager')
            current = single.contract_bytes(single.TARGETS, {
                name for name, _, _ in single.TARGETS if name not in self.originals})
            (self.bundle / 'profile-targets.txt').write_bytes(current)
            single.validate_update_contract(old, self.bundle)
        (self.bundle / 'profile-targets.txt').write_bytes(single.contract_bytes(single.TARGETS, {
            name for name, _, _ in single.TARGETS
            if name not in self.originals and name != 'libcarplay_hook.so'}))
        with self.assertRaisesRegex(ValueError, 'Added target baseline must be absent: libcarplay_hook.so'):
            single.validate_update_contract(old, self.bundle)

    def test_marker_bundle_of_the_previous_build_stays_readable(self):
        # Earlier builds of this contract had three columns and marker files.
        old = self.root / 'old'
        old.mkdir()
        (old / 'profile-targets.txt').write_bytes(single.contract_bytes(single.TARGETS))
        for name in single.RETIRED:
            (old / (name + '.retired')).write_bytes(b'absent\n')
        (old / 'carplay_hook.jar.absent').write_bytes(b'absent\n')
        self.assertEqual(single.retained_targets(old), single.TARGETS)
        self.assertEqual(single.removed_on_install(old), set(single.RETIRED))
        self.assertEqual(single.factory_absent(old), {'carplay_hook.jar'})
        self.assertEqual(single.previous_cksum(old, 'flag_atlas.rgba', crc), b'absent\n')
        stage = self.root / 'stage'
        stage.mkdir()
        single.write_contract(stage)
        single.validate_update_contract(old, stage)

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
        for name, _, _ in single.ENABLE_FILES:
            (self.hooks / name).write_bytes(b'left by an earlier build\n')
        self.run_action('install')
        for name, _, _ in single.ENABLE_FILES:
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
            if name in single.RETIRED:
                self.assertFalse(target.exists(), name)
            else:
                self.assertEqual(target.read_bytes(), (self.bundle / name).read_bytes(), name)

    def prepare_update(self):
        self.run_action('install')
        old = {}
        for name, target, _ in self.targets:
            if name in single.RETIRED:
                old[name] = None
                (self.bundle / (name + '.previous.cksum')).write_bytes(b'absent\n')
                continue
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
            if name not in single.RETIRED:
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
        manager = str(self.hooks / 'carplay_manager')
        config_original = str(self.bundle / 'smartphone_integrator.json.original')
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
