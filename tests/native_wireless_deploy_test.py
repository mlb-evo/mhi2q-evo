"""Exercise native deploy orchestration with fake transport only."""
import hashlib
import contextlib
import io
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
import native_wireless_deploy as deploy
from verify_native_wireless_readback import INSTALL, PFS, VIDEOS


class DeployTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        source = self.root / 'build/p5092-native-wireless'
        source.mkdir(parents=True)
        (self.root / 'local_logs').mkdir()
        files = set(INSTALL) | {'smartphone_integrator.original', 'btstack.original',
                                'carplay_hook.jar.original', 'carplay_hook.jar.alternate.original'}
        files |= set(VIDEOS) | {n + '.original' for n in PFS + VIDEOS}
        for n in files:
            (source / n).write_bytes(('fixture:' + n).encode())
        (source / 'transaction-token').write_text('a' * 32 + '\n')
        (source / 'SHA256SUMS').write_text(''.join(hashlib.sha256(p.read_bytes()).hexdigest() + '  ' + p.name + '\n' for p in sorted(source.iterdir())))
        self.source = source
        (source / 'profile-targets.txt').write_bytes(self.current_contract())
        (source / 'framework.json.stock.cksum').write_bytes(b'123 456\n')
        self.calls = []
        self.bundle = None
        self.mode = None
        self.fail_tool = None
        self.fail_cleanup = False
        self.fail_install_cleanup = False
        self.corrupt_restore = False
        self.collect_logs = ('carplay-si-hook.log', 'carplay_video_probe.log')
        # collect reads ssh output: route it through the (possibly patched) transport.
        capture = patch.object(deploy, 'transport_capture', side_effect=lambda args: (
            deploy.transport(args), ''.join(deploy.COLLECT_MARK + n + '\n' for n in self.collect_logs)))
        capture.start()
        self.addCleanup(capture.stop)
        self.unified_source()
        (self.source / 'single-profile').write_bytes(deploy.single.PROFILE)
        # Frozen earlier contracts also list the enable files and the DIO library;
        # they carried NAME.absent marker files.
        for name, target, mode in deploy.single.TARGETS + deploy.single.PRE_ENABLE_REMOVAL_TARGETS:
            if not (self.source / name).exists():
                (self.source / name).write_bytes(('single fixture ' + name).encode())
            if not (self.source / (name + '.original')).exists():
                (self.source / (name + '.absent')).write_bytes(b'absent\n')
        (self.source / 'profile-targets.txt').write_bytes(self.current_contract())
        (self.source / 'SHA256SUMS').write_text(''.join(
            hashlib.sha256(p.read_bytes()).hexdigest() + '  ' + p.name + '\n'
            for p in sorted(self.source.iterdir()) if p.name != 'SHA256SUMS'))

    def test_manager_fallback_capture(self):
        logs = self.root / 'tmp'
        logs.mkdir()
        (logs / 'carplay-manager.log.123').write_text('primary_log_failed operation=opened_identity\n')
        victim = self.root / 'private'
        victim.write_text('must not collect\n')
        (logs / 'carplay-manager.log.124').symlink_to(victim)
        output = self.root / 'fallback.log'
        command = deploy.manager_fallback_capture_command(str(output))
        command = command.replace('/tmp/carplay-manager.log.', str(logs / 'carplay-manager.log.'))
        subprocess.run(['sh', '-c', 'set -eu; ' + command], check=True)
        self.assertEqual(output.read_text(), 'MANAGER_LOG carplay-manager.log.123\n'
                         'primary_log_failed operation=opened_identity\n')
        self.assertEqual(output.stat().st_mode & 0o777, 0o600)
        for forbidden in ('printf', 'dirname', 'mkdir', 'cksum', 'cmp'):
            self.assertNotIn(forbidden, command)

    def test_restore_reclaims_its_partial_readback_before_one_bundle_upload(self):
        session, state, bundle = deploy.new_session(self.root)
        with patch.object(deploy, 'transport', side_effect=self.transport):
            deploy.upload(bundle, 'restore')
        self.assertEqual([call[0] for call in self.calls], ['ssh', 'scp'])
        hooks = self.root / 'hooks'
        staged = hooks / bundle.name
        staged.mkdir(parents=True)
        token = staged / 'transaction-token'
        proof = staged / 'readback.wireless_video_decoder'
        proof.write_bytes(b'partial proof')
        capture = staged / 'capture.maneuver_render.log'
        capture.write_bytes(b'captured')
        command = self.calls[0][-1].replace(deploy.remote_path(bundle), str(staged))
        locks = [self.root / ('lock%d' % i) for i in range(len(deploy.INSTALL_LOCKS))]
        for remote, local in zip(deploy.INSTALL_LOCKS, locks):
            command = command.replace(remote, str(local))
        command = 'mount() { :; }; ' + command.replace('/mnt/app/root/hooks', str(hooks))

        def preflight():
            subprocess.run(['sh', '-c', command], check=True)

        token.write_text('other\n')
        preflight()
        self.assertTrue(proof.is_file())
        token.write_text(state['token'] + '\n')
        locks[0].touch()
        preflight()
        self.assertTrue(proof.is_file())
        locks[0].unlink()
        preflight()
        self.assertFalse(proof.exists())
        self.assertEqual(capture.read_bytes(), b'captured')

    def transport(self, args):
        self.calls.append(args)
        if self.fail_tool == args[0]:
            return 124
        if self.fail_cleanup and args[0] == 'ssh' and 'rm -rf ' in args[-1]:
            return 124
        if self.fail_install_cleanup and args[0] == 'ssh' and '/readback.*; fi' in args[-1]:
            return 124
        if args[0] == 'scp':
            self.assertEqual(args[1], '-r')
            if args[2].startswith('mmi:'):
                output = Path(args[3])
                if args[2].startswith('mmi:/tmp/'):
                    for path in args[2][len('mmi:'):].split(' '):
                        self.assertTrue(path.startswith('/tmp/'))
                        (output / path[len('/tmp/'):]).write_text('log ' + path + '\n')
                    return 0
                self.assertTrue(args[2].endswith('/readback.*'))
                if self.mode:
                    names = tuple(n for n in INSTALL if (self.bundle / n).is_file()) + VIDEOS if self.mode == 'install' else (
                        'smartphone_integrator.original', 'btstack.original') + tuple(n + '.original' for n in PFS + VIDEOS)
                    for n in names:
                        (output / ('readback.' + n)).write_bytes((self.bundle / n).read_bytes())
                    for n, original in (('smartphone_integrator.stock', 'smartphone_integrator.original'),
                                        ('btstack.stock', 'btstack.original'),
                                        ('carplay_hook.jar.before-native-si', 'carplay_hook.jar.original')):
                        (output / ('readback.' + n)).write_bytes((self.bundle / original).read_bytes())
                    if self.mode == 'restore':
                        (output / 'readback.carplay_hook.jar.restored').write_bytes((self.bundle / 'carplay_hook.jar.original').read_bytes())
                    if deploy.unified_bundle.is_unified(self.bundle):
                        for name in deploy.unified_bundle.MANAGED:
                            original = self.bundle / (name + '.original')
                            if self.mode == 'restore' and not original.is_file():
                                (output / ('readback.' + name + '.absent')).write_bytes(b'absent\n')
                            else:
                                source = original if self.mode == 'restore' else self.bundle / name
                                (output / ('readback.' + name)).write_bytes(source.read_bytes())
                    if deploy.single.is_single(self.bundle):
                        removed = (deploy.single.removed_on_install(self.bundle) if self.mode == 'install'
                                   else deploy.single.factory_absent(self.bundle))
                        for name, target, mode in deploy.single.retained_targets(self.bundle):
                            original = self.bundle / (name + '.original')
                            if name in removed:
                                (output / ('readback.' + name)).unlink(missing_ok=True)
                                (output / ('readback.' + name + '.absent')).write_bytes(b'absent\n')
                            else:
                                source = original if self.mode == 'restore' else self.bundle / name
                                (output / ('readback.' + name)).write_bytes(source.read_bytes())
                    if self.mode == 'restore' and self.corrupt_restore:
                        (output / 'readback.carplay_hook.jar').write_bytes(b'bad restore')
                        (output / 'readback.smartphone_integrator.original').write_bytes(b'bad restore')
            else:
                uploaded = Path(args[2])
                self.bundle = (uploaded.parent.parent / uploaded.name
                               if uploaded.parent.name == 'upload-install' else uploaded)
        elif 'install_native_wireless.sh install' in args[-1]:
            self.mode = 'install'
        elif 'install_native_wireless.sh restore' in args[-1]:
            self.mode = 'restore'
        return 0

    def refresh_source(self):
        (self.source / 'SHA256SUMS').write_text(''.join(
            hashlib.sha256(path.read_bytes()).hexdigest() + '  ' + path.name + '\n'
            for path in sorted(self.source.iterdir()) if path.name != 'SHA256SUMS'))

    def test_update_over_installed_build_without_restore_or_extra_transfers(self):
        with patch.object(deploy, 'transport', side_effect=self.transport):
            old_session, old_state, old_bundle = deploy.new_session(self.root)
            deploy.replace('install', old_session, old_state, old_bundle)
            old_manifest = (old_bundle / 'SHA256SUMS').read_bytes()
            (self.source / 'carplay_manager').write_bytes(b'fresh manager')
            self.refresh_source()
            self.calls.clear()
            session, state, bundle = deploy.prepare_install(self.root)
            self.assertEqual(self.calls, [])  # Preparing update is entirely local.
            self.assertEqual(deploy.select(root=self.root)[0], old_session)
            self.assertEqual(state['previous_session'], str(old_session))
            self.assertEqual((bundle / 'carplay_manager.previous.cksum').read_bytes(),
                             subprocess.check_output(['cksum'], input=(old_bundle / 'carplay_manager').read_bytes()))
            deploy.replace('install', session, state, bundle)
            # One-time reclaim of the installed predecessor's historical captures.
            self.assertEqual([call[0] for call in self.calls], ['ssh', 'ssh', 'scp', 'ssh', 'scp', 'ssh'])
            self.assertIn('captures ' + deploy.remote_path(old_bundle), self.calls[0][-1])
            self.assertFalse(any('install_native_wireless.sh restore' in call[-1] for call in self.calls))
            self.assertEqual(deploy.load(old_session)[1]['phase'], 'superseded')
            self.assertEqual(deploy.load(old_session)[1]['superseded_by'], str(session))
            self.assertEqual((old_bundle / 'SHA256SUMS').read_bytes(), old_manifest)
            self.assertEqual(deploy.select(root=self.root)[0], session)
            # Repeated update creates another fresh session, retaining both older bundles.
            next_session, next_state, _ = deploy.prepare_install(self.root)
            self.assertEqual(next_state['previous_session'], str(session))
            self.assertNotEqual(next_session, session)

    def test_update_from_packaged_identity_to_manager_owned_state(self):
        with patch.object(deploy, 'transport', side_effect=self.transport):
            old_session, old_state, old_bundle = deploy.new_session(self.root)
            deploy.replace('install', old_session, old_state, old_bundle)
            old_manifest = (old_bundle / 'SHA256SUMS').read_bytes()
            (self.source / 'identity.bin').unlink()
            self.refresh_source()
            self.calls.clear()
            session, state, bundle = deploy.prepare_install(self.root)
            self.assertEqual(self.calls, [])
            self.assertFalse((bundle / 'identity.bin').exists())
            deploy.replace('install', session, state, bundle)
            self.assertFalse((Path(state['readback']) / 'readback.identity.bin').exists())
            self.assertEqual((old_bundle / 'SHA256SUMS').read_bytes(), old_manifest)
            # The old frozen proof is still mandatory for the old session.
            proof = Path(old_state['readback'])
            deploy.verify(proof, 'install', expected=old_bundle)
            (proof / 'readback.identity.bin').write_bytes(b'corrupt old identity proof')
            with self.assertRaisesRegex(ValueError, 'identity differs'):
                deploy.verify(proof, 'install', expected=old_bundle)

    def test_update_adds_only_missing_audio_target_and_preserves_frozen_recovery(self):
        # The frozen pre-audio contract still listed the enable files and the DIO
        # library, and predates the GEM menu.
        previous_targets = deploy.single.PRE_AUDIO_TARGETS
        (self.source / 'profile-targets.txt').write_bytes(deploy.single.contract_bytes(previous_targets))
        self.refresh_source()
        with patch.object(deploy, 'transport', side_effect=self.transport):
            old_session, old_state, old_bundle = deploy.new_session(self.root)
            deploy.replace('install', old_session, old_state, old_bundle)
            proof = Path(old_state['readback'])
            self.assertFalse((proof / 'readback.carplay_audio_service').exists())
            old_manifest = (old_bundle / 'SHA256SUMS').read_bytes()
            (self.source / 'profile-targets.txt').write_bytes(self.current_contract())
            self.refresh_source()
            self.calls.clear()
            session, state, bundle = deploy.prepare_install(self.root)
            self.assertEqual(self.calls, [])
            self.assertEqual((bundle / 'carplay_audio_service.previous.cksum').read_bytes(), b'absent\n')
            self.assertFalse((bundle / 'si_wireless.enabled.previous.cksum').exists())
            deploy.replace('install', session, state, bundle)
            self.assertEqual(sum(call[0] == 'scp' and not call[2].startswith('mmi:')
                                 for call in self.calls), 1)
            self.assertTrue((Path(state['readback']) / 'readback.carplay_audio_service').is_file())
            self.assertEqual((old_bundle / 'SHA256SUMS').read_bytes(), old_manifest)
            deploy.verify(proof, 'install', expected=old_bundle)
            deploy.replace('restore', session, state, bundle)
            self.assertEqual((Path(state['readback']) / 'readback.carplay_audio_service.absent').read_bytes(), b'absent\n')

    def test_update_requires_verified_previous_bytes_and_same_contract(self):
        with patch.object(deploy, 'transport', side_effect=self.transport):
            old_session, old_state, old_bundle = deploy.new_session(self.root)
            deploy.replace('install', old_session, old_state, old_bundle)
        self.calls.clear()
        for name in ('profile-targets.txt', 'framework.json.stock.cksum'):
            before = (self.source / name).read_bytes()
            (self.source / name).write_bytes(before + b'changed')
            self.refresh_source()
            with self.subTest(name=name), self.assertRaisesRegex(ValueError, 'contract'):
                deploy.prepare_install(self.root)
            (self.source / name).write_bytes(before)
            self.refresh_source()
        (Path(old_state['readback']) / 'readback.carplay_manager').write_bytes(b'corrupt proof')
        with self.assertRaisesRegex(ValueError, 'installed readback differs'):
            deploy.prepare_install(self.root)
        self.assertEqual(self.calls, [])

    def test_failed_update_keeps_previous_recovery_and_selects_pending_successor(self):
        with patch.object(deploy, 'transport', side_effect=self.transport):
            old_session, old_state, old_bundle = deploy.new_session(self.root)
            deploy.replace('install', old_session, old_state, old_bundle)
            session, state, bundle = deploy.prepare_install(self.root)
            self.fail_tool = 'scp'
            with self.assertRaises(RuntimeError):
                deploy.replace('install', session, state, bundle)
        self.assertEqual(deploy.load(old_session)[1]['phase'], 'installed')
        self.assertEqual(deploy.select(root=self.root)[0], session)
        with self.assertRaisesRegex(ValueError, 'Previous update is unfinished'):
            deploy.prepare_install(self.root)
        self.assertTrue(old_bundle.is_dir())
        self.fail_tool = None
        with patch.object(deploy, 'transport', side_effect=self.transport):
            deploy.replace('restore', session, state, bundle)
        self.assertEqual(deploy.load(old_session)[1]['phase'], 'superseded')
        with self.assertRaisesRegex(ValueError, 'Expected one current'):
            deploy.select(root=self.root)

    def test_current_installed_session_wins_over_historical_failed_attempt(self):
        stale = deploy.new_session(self.root)
        stale[1]['phase'] = 'install_started'
        deploy.save(stale[0], stale[1])
        with patch.object(deploy, 'transport', side_effect=self.transport):
            session, state, bundle = deploy.new_session(self.root)
            deploy.replace('install', session, state, bundle)
        self.assertEqual(deploy.select(root=self.root)[0], session)
        _, fresh_state, _ = deploy.prepare_install(self.root)
        self.assertEqual(fresh_state['previous_session'], str(session))

    def test_automatic_selection_ignores_historical_profiles_but_explicit_recovery_remains(self):
        current = deploy.new_session(self.root)
        historical = deploy.new_session(self.root)
        old_bundle = historical[2]
        (old_bundle / 'single-profile').unlink()
        (old_bundle / 'SHA256SUMS').write_text(''.join(
            hashlib.sha256(p.read_bytes()).hexdigest() + '  ' + p.name + '\n'
            for p in sorted(old_bundle.iterdir()) if p.name != 'SHA256SUMS'))
        self.assertEqual(deploy.select(root=self.root)[0], current[0])
        self.assertEqual(deploy.select(historical[0], root=self.root)[0], historical[0])

    def test_new_legacy_install_rejected_without_transport(self):
        (self.source / 'unified-manager.profile').unlink()
        (self.source / 'SHA256SUMS').write_text(''.join(
            hashlib.sha256(p.read_bytes()).hexdigest() + '  ' + p.name + '\n'
            for p in sorted(self.source.iterdir()) if p.name != 'SHA256SUMS'))
        with patch.object(deploy, 'transport', side_effect=self.transport):
            with self.assertRaisesRegex(ValueError, 'Only the SI-owned unified'):
                deploy.new_session(self.root)
        self.assertEqual(self.calls, [])

    def test_install_collect_restore_frozen_bundle_and_single_transfers(self):
        with patch.object(deploy, 'transport', side_effect=self.transport):
            session, state, bundle = deploy.new_session(self.root)
            deploy.replace('install', session, state, bundle)
            self.assertEqual(state['phase'], 'installed')
            self.assertEqual(len([a for a in self.calls if a[0] == 'scp' and not a[2].startswith('mmi:')]), 1)
            self.assertEqual(len([a for a in self.calls if a[0] == 'scp' and a[2].startswith('mmi:')]), 1)
            # Rebuild cannot change the retained original/restore package.
            (self.source / 'libsi_wireless.so').write_bytes(b'new build')
            before_collect = len(self.calls)
            deploy.collect(session, state, bundle)
            collect_calls = self.calls[before_collect:]
            self.assertEqual([a[0] for a in collect_calls], ['ssh', 'scp', 'ssh'])
            prefix = '/tmp/wcp-collect.' + state['token'] + '.capture.'
            # Stored logs are downloaded where they are, all in one SCP connection;
            # only the generated captures are written (to /tmp).
            self.assertEqual(collect_calls[1][1:3], ['-r', 'mmi:' + ' '.join(
                ['/tmp/carplay-si-hook.log', '/tmp/carplay_video_probe.log',
                 prefix + deploy.SYSTEM_LOG, prefix + deploy.MANAGER_FALLBACK_LOG])])
            self.assertNotIn('/tmp/bt_wireless_network.log', collect_calls[0][-1])
            for call in collect_calls:
                self.assertNotIn('mount -uw', call[-1])
                self.assertNotIn('cp -p', call[-1])
                self.assertNotIn(deploy.remote_path(bundle) + '/capture', call[-1])
            self.assertEqual(collect_calls[2][-1], 'rm -f ' + prefix + '*')
            self.assertEqual({p.name for p in Path(state['capture']).iterdir()},
                             {'capture.carplay-si-hook.log', 'capture.carplay_video_probe.log',
                              'capture.' + deploy.SYSTEM_LOG, 'capture.' + deploy.MANAGER_FALLBACK_LOG})
            self.assertEqual((Path(state['capture']) / 'capture.carplay-si-hook.log').read_text(),
                             'log /tmp/carplay-si-hook.log\n')
            self.assertEqual(Path(state['readback']).name.split('.')[0], 'readback-install')
            self.assertEqual(deploy.load(session)[1]['capture'], state['capture'])
            deploy.replace('restore', session, state, bundle)
            self.assertEqual(state['phase'], 'restored')
            self.assertEqual(state['remote_cleanup'], 'complete')
            self.assertEqual(deploy.load(session)[2], bundle)
            uploads = [a for a in self.calls if a[0] == 'scp' and not a[2].startswith('mmi:')]
            self.assertEqual(len(uploads), 2)
            self.assertEqual(uploads[-1][2], str(bundle))
            install_source = Path(uploads[0][2])
            self.assertEqual(install_source.name, bundle.name)
            self.assertEqual(install_source, bundle)
            self.assertTrue((install_source / 'smartphone_integrator.original').is_file())
            self.assertTrue((install_source / 'smartphone_integrator.json.original').is_file())
            commands = '\n'.join(a[-1] for a in self.calls if a[0] == 'ssh')
            for word in ('mkdir', 'dirname', 'cksum', 'cmp', 'printf'):
                # A filename such as framework.json.stock.cksum is allowed.
                self.assertNotRegex(commands, r'(?:^|[;\s])' + word + r'(?:\s|;|$)')
            self.assertIn('resume=--resume', commands)
            for name in ('carplay_video_start.log', 'carplay_video_service.log',
                         'carplay_video_service.log.1', 'carplay_video_probe.log',
                         'carplay_video_probe.log.1', 'maneuver_render.log'):
                self.assertIn('/tmp/' + name, commands)
                self.assertIn(deploy.COLLECT_MARK + name, commands)
            cleanups = [a for a in self.calls if a[0] == 'ssh' and 'rm -rf ' in a[-1]]
            self.assertEqual(len(cleanups), 1)
            self.assertGreater(self.calls.index(cleanups[0]),
                               max(i for i, a in enumerate(self.calls) if a[0] == 'scp'))
            self.assertIn('rm -rf ' + deploy.remote_path(bundle), cleanups[0][-1])
            self.assertIn('transaction-token', cleanups[0][-1])
            self.assertIn('test ! -L ' + deploy.remote_path(bundle), cleanups[0][-1])
            self.assertIn('test ! -e /tmp/carplay_video_auto.install-lock', cleanups[0][-1])
            self.assertIn('mount -ur /net/mmx/mnt/app', cleanups[0][-1])
            self.assertTrue(bundle.is_dir())
            proof = Path(state['readback'])
            self.assertTrue(proof.is_dir())
            self.assertTrue(all(p.name.startswith('readback.') for p in proof.iterdir()))
            self.assertFalse((proof / 'readback.libsi_wireless.so').exists())
            self.assertIn('rm -f ' + deploy.remote_path(bundle) + '/readback.*; sh ', commands)

    def current_contract(self):
        # Factory state: the targets the fixture has complete originals for.
        return deploy.single.contract_bytes(deploy.single.TARGETS, {
            name for name, _, _ in deploy.single.TARGETS if not (self.source / (name + '.original')).is_file()})

    def unified_source(self):
        (self.source / 'unified-manager.profile').write_bytes(deploy.unified_bundle.PROFILE)
        for name in deploy.unified_bundle.MANAGED:
            (self.source / name).write_bytes(('complete fixture ' + name).encode())
            suffix = '.original' if name.endswith('.json') else '.absent'
            (self.source / (name + suffix)).write_bytes(b'original config' if suffix == '.original' else b'absent\n')
        (self.source / 'SHA256SUMS').write_text(''.join(
            hashlib.sha256(path.read_bytes()).hexdigest() + '  ' + path.name + '\n'
            for path in sorted(self.source.iterdir()) if path.name != 'SHA256SUMS'))

    def test_unified_single_transfers_full_restore_listing_and_grouped_readback(self):
        self.unified_source()
        output = io.StringIO()
        with contextlib.redirect_stdout(output), patch.object(deploy, 'ROOT', self.root):
            self.test_install_collect_restore_frozen_bundle_and_single_transfers()
        self.assertIn('smartphone_integrator.json.original', output.getvalue())
        # The single-profile listing comes from profile-targets.txt.
        self.assertIn('-\t/mnt/app/root/hooks/carplay_manager\tremove file absent from the factory state',
                      output.getvalue())
        self.assertIn('carplay_manager\t/mnt/app/root/hooks/carplay_manager\t'
                      'complete native wireless SI replacement', output.getvalue())
        cleanup = next(args[-1] for args in self.calls if args[0] == 'ssh' and 'rm -rf ' in args[-1])
        self.assertIn('carplay-manager.install-lock', cleanup)
        self.assertTrue(any(deploy.COLLECT_MARK + 'carplay-manager.log' in args[-1] for args in self.calls if args[0] == 'ssh'))
        # Execute only the generated cleanup shell against a local directory.
        staged = self.root / 'local-staging'
        staged.mkdir()
        (staged / 'transaction-token').write_text('a' * 32 + '\n')
        manager_lock = self.root / 'manager-lock'
        cleanup = cleanup.replace(deploy.remote_path(self.bundle), str(staged))
        cleanup = cleanup.replace('/mnt/app/root/hooks/carplay-manager.install-lock', str(manager_lock))
        cleanup = cleanup.replace('/tmp/carplay_video_auto.install-lock', str(self.root / 'video-lock'))
        cleanup = cleanup.replace('/mnt/app/eso/bin/apps/btstack.loader-lock', str(self.root / 'bt-lock'))
        manager_lock.write_text('foreign')
        self.assertNotEqual(subprocess.run(['sh', '-c', 'mount() { :; }; ' + cleanup], capture_output=True).returncode, 0)
        self.assertTrue(staged.exists())
        manager_lock.unlink()
        self.assertEqual(subprocess.run(['sh', '-c', 'mount() { :; }; ' + cleanup], capture_output=True).returncode, 0)
        self.assertFalse(staged.exists())

    def test_collect_failure_retains_previous_capture_without_retry(self):
        session, state, bundle = deploy.new_session(self.root)
        state['capture'] = 'previous-capture'
        deploy.save(session, state)
        self.fail_tool = 'scp'
        with patch.object(deploy, 'transport', side_effect=self.transport):
            with self.assertRaisesRegex(RuntimeError, 'no automatic retry'):
                deploy.collect(session, state, bundle)
        self.assertEqual([a[0] for a in self.calls], ['ssh', 'scp'])
        self.assertEqual(deploy.load(session)[1]['capture'], 'previous-capture')
        self.assertEqual(state['capture'], 'previous-capture')
        self.assertEqual(len(list(session.glob('readback-collect.*'))), 1)

    def test_system_capture_runs_without_hu_utilities_and_retains_native_failures(self):
        tools = self.root / 'host-tools'
        tools.mkdir()
        for name, body in (('date', 'echo HOST_DATE'),
                           ('pidin', 'echo HOST_BTSTACK_PROCESS; exit 7'),
                           ('sloginfo', 'echo HOST_SLOG_MUST_NOT_RUN')):
            script = tools / name
            script.write_text('#!/bin/sh\n' + body + '\n')
            script.chmod(0o755)
        output = self.root / 'native snapshot.log'
        # A stale capture symlink must be replaced, without writing its target.
        target = self.root / 'untouched'
        target.write_text('original')
        output.symlink_to(target)
        command = deploy.system_capture_command(output)
        for forbidden in ('printf', 'dirname', 'cksum', 'cmp', 'mkdir'):
            self.assertNotIn(forbidden, command)
        subprocess.run(['/bin/sh', '-ec', command], check=True,
                       env=dict(os.environ, PATH=str(tools) + ':/bin'))
        self.assertFalse(output.is_symlink())
        self.assertEqual(target.read_text(), 'original')
        self.assertEqual(output.stat().st_mode & 0o777, 0o600)
        text = output.read_text()
        for marker in ('HOST_DATE', 'HOST_BTSTACK_PROCESS', 'PIDIN_FAILED status=7',
                       'NATIVE_SYSTEM_END'):
            self.assertIn(marker, text)
        # The full system slog (~1.3 MB of firmware noise) is no longer captured.
        self.assertNotIn('HOST_SLOG_MUST_NOT_RUN', text)
        self.assertNotIn('sloginfo', command)

    def test_collect_accepts_native_system_capture_in_single_readback(self):
        session, state, bundle = deploy.new_session(self.root)
        def fake_transport(args):
            code = self.transport(args)
            if args[0] == 'scp':
                prefix = 'wcp-collect.' + state['token'] + '.capture.'
                (Path(args[3]) / (prefix + deploy.SYSTEM_LOG)).write_text('native events\n')
                (Path(args[3]) / (prefix + deploy.MANAGER_FALLBACK_LOG)).write_text('manager fallback\n')
            return code
        with patch.object(deploy, 'transport', side_effect=fake_transport):
            deploy.collect(session, state, bundle)
        self.assertEqual([call[0] for call in self.calls], ['ssh', 'scp', 'ssh'])
        self.assertNotIn('sloginfo', self.calls[0][-1])
        self.assertIn('pidin ar', self.calls[0][-1])
        self.assertIn('native events', (Path(state['capture']) / ('capture.' + deploy.SYSTEM_LOG)).read_text())
        self.assertIn('carplay-manager.log.[0-9]*', self.calls[0][-1])
        self.assertEqual((Path(state['capture']) / ('capture.' + deploy.MANAGER_FALLBACK_LOG)).read_text(),
                         'manager fallback\n')

    def test_collect_reports_only_stored_regular_logs_and_writes_only_generated_files(self):
        session, state, bundle = deploy.new_session(self.root)
        commands = []
        def fake_capture(args):
            commands.append(args[-1])
            return 124, None
        with patch.object(deploy, 'transport_capture', side_effect=fake_capture), \
                patch.object(deploy, 'transport', side_effect=self.transport):
            with self.assertRaisesRegex(RuntimeError, 'no automatic retry'):
                deploy.collect(session, state, bundle)
        self.assertEqual([a[0] for a in self.calls], [])  # No SCP after an ambiguous ssh.
        command = commands[0]
        for word in ('mkdir', 'dirname', 'cksum', 'cmp', 'printf', 'cp '):
            self.assertNotRegex(command, r'(?:^|[;\s])' + word.strip() + r'(?:\s|;|$)')
        tmp = self.root / 'tmp'
        tmp.mkdir()
        staged = self.root / 'staged'
        staged.mkdir()
        (staged / 'transaction-token').write_text(state['token'] + '\n')
        (tmp / 'carplay-manager.log').write_text('stored manager log\n')
        victim = self.root / 'private'
        victim.write_text('must not report\n')
        (tmp / 'carplay_java.log').symlink_to(victim)
        tools = self.root / 'host-tools'
        tools.mkdir()
        for name in ('date', 'pidin', 'sloginfo'):
            (tools / name).write_text('#!/bin/sh\necho HOST_' + name + '\n')
            (tools / name).chmod(0o755)
        command = command.replace(deploy.remote_path(bundle), str(staged)).replace('/tmp/', str(tmp) + '/')
        result = subprocess.run(['/bin/sh', '-c', command], capture_output=True, text=True, check=True,
                                env=dict(os.environ, PATH=str(tools) + ':/bin:/usr/bin'))
        self.assertEqual(result.stdout, deploy.COLLECT_MARK + 'carplay-manager.log\n')
        self.assertIn('Missing log: carplay_java.log', result.stderr)
        prefix = 'wcp-collect.' + state['token'] + '.capture.'
        self.assertEqual(sorted(p.name for p in tmp.iterdir()),
                         sorted(['carplay-manager.log', 'carplay_java.log',
                                 prefix + deploy.MANAGER_FALLBACK_LOG, prefix + deploy.SYSTEM_LOG]))
        self.assertEqual(list(staged.iterdir()), [staged / 'transaction-token'])
        self.assertIn('HOST_pidin', (tmp / (prefix + deploy.SYSTEM_LOG)).read_text())

    def test_collect_rejects_unexpected_log_report(self):
        session, state, bundle = deploy.new_session(self.root)
        for output in (deploy.COLLECT_MARK + '../etc/passwd\n',
                       (deploy.COLLECT_MARK + 'carplay-manager.log\n') * 2):
            with self.subTest(output=output), \
                    patch.object(deploy, 'transport_capture', return_value=(0, output)), \
                    patch.object(deploy, 'transport', side_effect=self.transport):
                with self.assertRaisesRegex(ValueError, 'Unexpected log report'):
                    deploy.collect(session, state, bundle)
        self.assertFalse(any(a[0] == 'scp' for a in self.calls))

    def test_collect_rejects_empty_or_unexpected_readback(self):
        session, state, bundle = deploy.new_session(self.root)
        for unexpected in (None, 'libsi_wireless.so', 'capture.unknown.log'):
            def fake_transport(args):
                if args[0] == 'scp' and unexpected:
                    (Path(args[3]) / unexpected).write_text('unexpected\n')
                return 0
            with self.subTest(unexpected=unexpected), patch.object(deploy, 'transport', side_effect=fake_transport):
                with self.assertRaises(ValueError):
                    deploy.collect(session, state, bundle)
            self.assertNotIn('capture', state)

    def test_cleanup_failure_retries_without_upload_or_reinstall(self):
        with patch.object(deploy, 'transport', side_effect=self.transport):
            session, state, bundle = deploy.new_session(self.root)
            self.fail_cleanup = True
            with self.assertRaisesRegex(RuntimeError, 'retry cleanup only'):
                deploy.replace('restore', session, state, bundle)
            self.assertEqual(deploy.load(session)[1]['phase'], 'restored')
            self.assertEqual(state['remote_cleanup'], 'started')
            self.calls.clear()
            self.fail_cleanup = False
            deploy.replace('restore', session, state, bundle)
            self.assertEqual(len(self.calls), 1)
            self.assertEqual(self.calls[0][0], 'ssh')
            self.assertIn('rm -rf ', self.calls[0][-1])
            self.assertEqual(state['remote_cleanup'], 'complete')
            self.calls.clear()
            deploy.replace('restore', session, state, bundle)
            self.assertEqual(self.calls, [])

    def test_restore_readback_failure_never_cleans_staging(self):
        with patch.object(deploy, 'transport', side_effect=self.transport):
            session, state, bundle = deploy.new_session(self.root)
            self.corrupt_restore = True
            with self.assertRaisesRegex(ValueError, 'Single-profile installed readback differs'):
                deploy.replace('restore', session, state, bundle)
            self.assertEqual(state['phase'], 'restore_started')
            self.assertFalse(any('rm -rf ' in a[-1] for a in self.calls))
            self.assertTrue(bundle.is_dir())

    def test_install_cleanup_failure_retries_on_collect_without_upload(self):
        with patch.object(deploy, 'transport', side_effect=self.transport):
            session, state, bundle = deploy.new_session(self.root)
            self.fail_install_cleanup = True
            with self.assertRaisesRegex(RuntimeError, 'without reinstalling'):
                deploy.replace('install', session, state, bundle)
            self.assertEqual(deploy.load(session)[1]['phase'], 'installed')
            self.assertEqual(state['remote_install_cleanup'], 'started')
            self.calls.clear()
            self.fail_install_cleanup = False
            deploy.collect(session, state, bundle)
            self.assertEqual([call[0] for call in self.calls], ['ssh', 'ssh', 'scp', 'ssh'])
            self.assertEqual(state['remote_install_cleanup'], 'complete')
            self.assertTrue(bundle.is_dir())

    def test_install_cleanup_requires_intact_local_proof(self):
        with patch.object(deploy, 'transport', side_effect=self.transport):
            session, state, bundle = deploy.new_session(self.root)
            deploy.replace('install', session, state, bundle)
        self.calls.clear()
        (Path(state['readback']) / 'readback.carplay_manager').write_bytes(b'bad')
        with patch.object(deploy, 'transport', side_effect=self.transport):
            with self.assertRaisesRegex(ValueError, 'installed readback differs'):
                deploy.cleanup_installed(session, state, bundle)
        self.assertEqual(self.calls, [])

    def test_install_readback_failure_never_cleans_staging(self):
        real_verify = deploy.verify
        def corrupt_readback(folder, mode=None, **kwargs):
            if mode == 'install':
                (Path(folder) / 'readback.carplay_manager').write_bytes(b'bad')
            return real_verify(folder, mode, **kwargs)
        with patch.object(deploy, 'transport', side_effect=self.transport), patch.object(deploy, 'verify', side_effect=corrupt_readback):
            session, state, bundle = deploy.new_session(self.root)
            with self.assertRaisesRegex(ValueError, 'installed readback differs'):
                deploy.replace('install', session, state, bundle)
        self.assertEqual(state['phase'], 'install_started')
        self.assertFalse(any('/readback.*; fi' in call[-1] for call in self.calls))

    def test_collect_reclaims_historical_verified_superseded_payloads(self):
        with patch.object(deploy, 'transport', side_effect=self.transport):
            old_session, old_state, old_bundle = deploy.new_session(self.root)
            deploy.replace('install', old_session, old_state, old_bundle)
            session, state, bundle = deploy.prepare_install(self.root)
            deploy.replace('install', session, state, bundle)
            old_state = deploy.load(old_session)[1]
            old_state.pop('remote_install_cleanup')  # Session from before cleanup existed.
            deploy.save(old_session, old_state)
            pending = deploy.new_session(self.root)
            pending[1]['phase'] = 'install_started'
            deploy.save(pending[0], pending[1])
            self.calls.clear()
            deploy.collect(session, state, bundle)
        self.assertEqual([call[0] for call in self.calls], ['ssh', 'ssh', 'ssh', 'scp', 'ssh'])
        self.assertIn(deploy.remote_path(old_bundle), self.calls[0][-1])
        self.assertNotIn(deploy.remote_path(pending[2]), self.calls[0][-1])
        self.assertEqual(deploy.load(old_session)[1]['remote_install_cleanup'], 'complete')
        # The superseded directory is then removed whole; the newer pending attempt is kept.
        self.assertIn('whole ' + deploy.remote_path(old_bundle), self.calls[1][-1])
        self.assertNotIn(pending[1]['session_id'], self.calls[1][-1])
        self.assertEqual(deploy.load(old_session)[1]['remote_reclaim'], 'complete')

    def test_reclaim_removes_stale_sessions_by_token_and_keeps_current(self):
        with patch.object(deploy, 'transport', side_effect=self.transport):
            obsolete = deploy.new_session(self.root)
            obsolete[1]['phase'] = 'install_started'
            deploy.save(obsolete[0], obsolete[1])
            os.utime(obsolete[0] / 'state.json', (1, 1))
            old = deploy.new_session(self.root)
            deploy.replace('install', *old)
            current = deploy.prepare_install(self.root)
            deploy.replace('install', *current)
        _, old_state, old_bundle = deploy.load(old[0])
        self.assertEqual(old_state['phase'], 'superseded')
        self.assertNotIn('remote_reclaim', old_state)  # Installed then: captures only.
        self.assertEqual(json.loads((obsolete[0] / 'state.json').read_text())['remote_reclaim'], 'complete')
        foreign = deploy.new_session(self.root)
        foreign[1]['phase'] = 'superseded'
        deploy.save(foreign[0], foreign[1])
        rows = deploy.stale_remote(current[0])
        self.assertEqual({(row[0], row[2]) for row in rows},
                         {(old[0].resolve(), True), (foreign[0].resolve(), True)})
        self.calls.clear()
        with patch.object(deploy, 'transport', side_effect=self.transport):
            deploy.reclaim_stale(current[0])
        command = self.calls[0][-1]
        for word in ('mkdir', 'dirname', 'cksum', 'cmp', 'printf'):
            self.assertNotRegex(command, r'(?:^|[;\s])' + word + r'(?:\s|;|$)')
        # Run the generated shell against local stand-ins for the HU directories.
        hooks = self.root / 'hooks'
        hooks.mkdir()
        def staged(bundle, token):
            path = hooks / bundle.name
            path.mkdir()
            (path / 'transaction-token').write_text(token + '\n')
            (path / 'capture.carplay-manager.log').write_text('old capture')
            return path
        old_dir = staged(old_bundle, old_state['token'])
        foreign_dir = staged(foreign[2], 'f' * 32)
        current_dir = staged(current[2], current[1]['token'])
        command = command.replace('/mnt/app/root/hooks', str(hooks))
        locks = [self.root / ('lock%d' % i) for i in range(len(deploy.INSTALL_LOCKS))]
        for remote, local in zip(deploy.INSTALL_LOCKS, locks):
            command = command.replace(remote.replace('/mnt/app/root/hooks', str(hooks)), str(local))
            command = command.replace(remote, str(local))
        command = 'mount() { :; }; ' + command
        locks[1].write_text('held')
        self.assertNotEqual(subprocess.run(['sh', '-c', command], capture_output=True).returncode, 0)
        self.assertTrue(old_dir.is_dir())
        locks[1].unlink()
        subprocess.run(['sh', '-c', command], check=True, capture_output=True)
        self.assertFalse(old_dir.exists())
        self.assertTrue((foreign_dir / 'capture.carplay-manager.log').is_file())
        self.assertTrue((current_dir / 'capture.carplay-manager.log').is_file())
        self.assertEqual(deploy.load(old[0])[1]['remote_reclaim'], 'complete')
        self.assertEqual(deploy.stale_remote(current[0]), [])

    def test_install_cleanup_shell_keeps_marker_captures_and_checks_locks(self):
        with patch.object(deploy, 'transport', side_effect=self.transport):
            session, state, bundle = deploy.new_session(self.root)
            deploy.replace('install', session, state, bundle)
        self.assertEqual([call[0] for call in self.calls], ['ssh', 'scp', 'ssh', 'scp', 'ssh'])
        command = self.calls[-1][-1]
        staged = self.root / 'staged'
        shutil.copytree(bundle, staged)
        (staged / 'capture.carplay-manager.log').write_text('keep capture')
        (staged / 'unknown').write_text('keep unknown')
        (staged / 'readback.carplay_manager').write_text('verified remotely')
        command = command.replace(deploy.remote_path(bundle), str(staged))
        locks = [self.root / name for name in ('video-lock', 'bt-lock', 'manager-lock')]
        for remote, local in zip(('/tmp/carplay_video_auto.install-lock',
                                  '/mnt/app/eso/bin/apps/btstack.loader-lock',
                                  '/mnt/app/root/hooks/carplay-manager.install-lock'), locks):
            command = command.replace(remote, str(local))
        command = 'mount() { :; }; ' + command
        def run():
            return subprocess.run(['sh', '-c', command], capture_output=True).returncode
        for lock in locks:
            lock.write_text('foreign')
            self.assertNotEqual(run(), 0)
            self.assertTrue((staged / 'carplay_manager').is_file())
            lock.unlink()
        token = staged / 'transaction-token'
        token.write_text('foreign\n')
        self.assertNotEqual(run(), 0)
        token.unlink()
        token.symlink_to(bundle / 'transaction-token')
        self.assertNotEqual(run(), 0)
        token.unlink()
        token.write_text(state['token'] + '\n')
        protected = self.root / 'protected'
        staged.rename(protected)
        staged.symlink_to(protected, target_is_directory=True)
        self.assertNotEqual(run(), 0)
        staged.unlink()
        protected.rename(staged)
        self.assertEqual(run(), 0)
        self.assertEqual({p.name for p in staged.iterdir()},
                         {'transaction-token', 'capture.carplay-manager.log', 'unknown'})
        self.assertEqual(run(), 0)  # Retry after ambiguous success.
        deploy.verify(bundle, expected=bundle)  # Full local recovery retained.

    def test_cleanup_requires_restore_proof(self):
        session, state, bundle = deploy.new_session(self.root)
        with patch.object(deploy, 'transport') as transport:
            with self.assertRaisesRegex(ValueError, 'verified restore'):
                deploy.cleanup_restored(session, state, bundle)
            state['phase'] = 'restored'
            state['readback'] = str(self.root / 'foreign-proof')
            with self.assertRaisesRegex(ValueError, 'outside the retained session'):
                deploy.cleanup_restored(session, state, bundle)
            transport.assert_not_called()

    def test_cleanup_shell_preserves_foreign_token_symlink_and_locks(self):
        with patch.object(deploy, 'transport', side_effect=self.transport):
            session, state, bundle = deploy.new_session(self.root)
            deploy.replace('restore', session, state, bundle)
        command = next(a[-1] for a in self.calls if a[0] == 'ssh' and 'rm -rf ' in a[-1])
        staged = self.root / 'staged'
        first_lock = self.root / 'video-lock'
        second_lock = self.root / 'bt-lock'
        command = command.replace(deploy.remote_path(bundle), str(staged))
        command = command.replace('/tmp/carplay_video_auto.install-lock', str(first_lock))
        command = command.replace('/mnt/app/eso/bin/apps/btstack.loader-lock', str(second_lock))
        # Only temporary local files; mount is a shell mock, no HU transport.
        command = 'mount() { :; }; ' + command
        def run():
            return subprocess.run(['sh', '-c', command], capture_output=True).returncode
        staged.mkdir()
        token_file = staged / 'transaction-token'
        token_file.write_text('foreign\n')
        self.assertNotEqual(run(), 0)
        self.assertTrue(staged.is_dir())
        token_file.write_text(state['token'] + '\n')
        for lock in (first_lock, second_lock):
            lock.write_text('lock')
            self.assertNotEqual(run(), 0)
            self.assertTrue(staged.is_dir())
            lock.unlink()
        staged.rename(self.root / 'protected-target')
        staged.symlink_to(self.root / 'protected-target', target_is_directory=True)
        self.assertNotEqual(run(), 0)
        self.assertTrue(token_file.is_file())
        staged.unlink()
        (self.root / 'protected-target').rename(staged)
        self.assertEqual(run(), 0)
        self.assertFalse(staged.exists())
        self.assertEqual(run(), 0)  # Already removed after an ambiguous outcome.

    def test_failure_retains_session_without_retry(self):
        self.fail_tool = 'scp'
        with patch.object(deploy, 'transport', side_effect=self.transport):
            session, state, bundle = deploy.new_session(self.root)
            with self.assertRaisesRegex(RuntimeError, 'no automatic retry'):
                deploy.replace('install', session, state, bundle)
            self.assertEqual(len([a for a in self.calls if a[0] == 'scp']), 1)
            self.assertEqual(deploy.load(session)[1]['phase'], 'install_started')
            self.assertEqual(deploy.select(root=self.root)[0], session)

    def test_explicit_legacy_restore_keeps_original_installer(self):
        old = self.root / 'local_logs/wireless-receiver.legacy'
        old.mkdir()
        (old / 'state.json').write_text(json.dumps({'phase': 'installed', 'target': 'mmi'}))
        with patch.object(deploy.subprocess, 'run') as run, patch.object(deploy, 'transport') as transport:
            run.return_value.returncode = 0
            self.assertEqual(deploy.main(['restore', '--session', str(old.resolve())]), 0)
            self.assertEqual(run.call_args.args[0][-3:], ['restore', '--session', str(old.resolve())])
            self.assertTrue(run.call_args.args[0][1].endswith('/scripts/wireless_receiver_probe.py'))
            transport.assert_not_called()

    def test_multiple_sessions_need_explicit_selection_and_have_unique_staging(self):
        first = deploy.new_session(self.root)
        second = deploy.new_session(self.root)
        self.assertNotEqual(deploy.remote_path(first[2]), deploy.remote_path(second[2]))
        with self.assertRaisesRegex(ValueError, 'specify --session'):
            deploy.select(root=self.root)
        self.assertEqual(deploy.select(first[0])[0], first[0])


if __name__ == '__main__':
    unittest.main()
