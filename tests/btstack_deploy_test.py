#!/usr/bin/env python3
import json
import os
import shutil
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
import uuid
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'scripts'))
import btstack_deploy as deploy


class LocalRemote:
    """Exercise real local file/rename/lock operations; never SSH or mount."""
    target = 'fixture'

    def run(self, command, data=None, **unused):
        if command.startswith('test "$(uname -s)"'):
            return b'123 /eso/bin/apps/btstack\n'  # Combined environment/process preflight.
        if command == deploy.process_command():
            return b'123 /eso/bin/apps/btstack\n'
        command = command.replace('mount -uw /net/mmx/mnt/app;', ':;').replace('; sync', '; :')
        result = subprocess.run(['sh', '-eu', '-c', command], input=data,
                                capture_output=True, timeout=5)
        if result.returncode:
            raise RuntimeError(result.stderr.decode() or 'shell failed')
        return result.stdout

    def read(self, path):
        if Path(path).is_symlink():
            raise RuntimeError('symlink')
        return Path(path).read_bytes()

    def exists(self, path):
        return Path(path).exists() or Path(path).is_symlink()

    def upload_new(self, path, data):
        with open(path, 'xb') as out:
            out.write(data)

    def upload_bundle(self, folder, files):
        bundle = Path(folder) / ('fixture-bundle-' + uuid.uuid4().hex)
        bundle.mkdir()
        shutil.copyfile(ROOT / 'deploy/wireless/install_payload.sh', bundle / 'install_payload.sh')
        for name, data in files.items():
            (bundle / name).write_bytes(data)
        return {name: str(bundle / name) for name in files}


class InstallerTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.folder = Path(self.tmp.name)
        self.stock, self.launcher, self.library = b'original fixture', b'launcher fixture', b'library fixture'
        self.paths = {key: str(self.folder / key.lower())
                      for key in ('TARGET', 'ORIGINAL', 'LIBRARY', 'ARM', 'LOG', 'LOCK')}
        self.paths['ACTIVE'] = self.paths['TARGET']
        self.paths['LAUNCH_LOG'] = str(self.folder / 'launcher.log')
        self.patches = patch.multiple(deploy, **self.paths, BT_STACK_HASH=deploy.sha(self.stock))
        self.patches.start()
        Path(deploy.TARGET).write_bytes(self.stock)
        self.remote = LocalRemote()
        self.payloads = {'bt_loader_launcher': self.launcher, 'libbt_loader_probe.so': self.library}

    def tearDown(self):
        self.patches.stop()
        self.tmp.cleanup()

    def test_connection_counts_use_production_read_and_upload_paths(self):
        class CountingRemote(deploy.Remote):
            def __init__(self):
                super().__init__('fixture')
                self.calls = 0

            def run(self, command, data=None, **kwargs):
                self.calls += 1
                return LocalRemote().run(command, data, **kwargs)

            def upload_bundle(self, folder, files):
                return LocalRemote().upload_bundle(folder, files)

        remote = CountingRemote()
        state = deploy.install(remote, self.folder, self.payloads)
        self.assertEqual(remote.calls, 15)
        remote.calls = 0
        deploy.restore(remote, self.folder, state, self.stock, self.launcher)
        self.assertEqual(remote.calls, 9)
        for changed, expected in ((False, 14), (True, 17)):
            payloads = dict(self.payloads)
            if changed:
                payloads['libbt_loader_probe.so'] = b'changed library'
            remote.calls = 0
            fresh = deploy.install(remote, self.folder, payloads,
                                   (state, self.stock, self.library))
            self.assertEqual(remote.calls, expected)
            deploy.restore(remote, self.folder, fresh, self.stock, self.launcher)

    def test_install_restore_and_retained_backup(self):
        Path(deploy.TARGET).chmod(0o751)
        state = deploy.install(self.remote, self.folder, self.payloads)
        self.assertEqual(Path(deploy.TARGET).read_bytes(), self.launcher)
        self.assertEqual(Path(deploy.TARGET).stat().st_mode & 0o777, 0o751)
        self.assertEqual(Path(deploy.ORIGINAL).read_bytes(), self.stock)
        self.assertFalse(Path(deploy.LOCK).exists())
        deploy.restore(self.remote, self.folder, state, self.stock, self.launcher)
        self.assertEqual(Path(deploy.TARGET).read_bytes(), self.stock)
        self.assertEqual(Path(deploy.TARGET).stat().st_mode & 0o777, 0o751)
        self.assertFalse(Path(deploy.ARM).exists())
        self.assertEqual(Path(deploy.ORIGINAL).read_bytes(), self.stock)

    def recovery_folder(self):
        folder = self.folder / 'recovered'
        folder.mkdir()
        return folder

    def test_lost_session_recovery_collect_state_and_restore(self):
        installed = deploy.install(self.remote, self.folder, self.payloads)
        (self.folder / 'state.json').unlink()
        folder = self.recovery_folder()
        with patch.object(self.remote, 'run', wraps=self.remote.run) as run:
            state = deploy.recover_session(self.remote, folder, self.payloads)
        self.assertEqual(run.call_count, 2)
        self.assertTrue(all(call.kwargs.get('read_only') for call in run.call_args_list))
        self.assertEqual(state['token'], installed['token'])
        self.assertFalse(Path(deploy.LOCK).exists())
        saved, original, launcher, library = deploy.session(folder)
        self.assertEqual(library, self.library)
        deploy.restore(self.remote, folder, saved, original, launcher)
        self.assertEqual(Path(deploy.TARGET).read_bytes(), self.stock)
        self.assertFalse(Path(deploy.ARM).exists())

    def test_recovery_resumes_matching_surviving_install_lock(self):
        installed = deploy.install(self.remote, self.folder, self.payloads)
        Path(deploy.LOCK).write_text(installed['token'] + '\n')
        Path(deploy.ARM).unlink()
        folder = self.recovery_folder()
        state = deploy.recover_session(self.remote, folder, self.payloads)
        deploy.restore(self.remote, folder, state, self.stock, self.launcher)
        self.assertFalse(Path(deploy.LOCK).exists())

    def test_recovery_captures_older_library_and_restore_uploads_only_stock(self):
        older = b'\x7fELF\x01\x01' + b'\0' * 12 + b'\x28\x00' + b'\0' * 32
        payloads = dict(self.payloads, **{'libbt_loader_probe.so': older})
        installed = deploy.install(self.remote, self.folder, payloads)
        (self.folder / 'state.json').unlink()
        folder = self.recovery_folder()
        for name in ('bundle-manifest.json', 'video-profile.json', 'receiver-identity.bin'):
            (folder / name).write_bytes(b'current bundle metadata')
        state = deploy.recover_session(self.remote, folder, self.payloads)
        self.assertEqual(state['token'], installed['token'])
        self.assertEqual(state['recovered_library_source'], 'installed-capture')
        self.assertEqual(deploy.session(folder)[3], older)
        for name in ('bundle-manifest.json', 'video-profile.json', 'receiver-identity.bin'):
            self.assertFalse((folder / name).exists())
        with patch.object(self.remote, 'upload_bundle', wraps=self.remote.upload_bundle) as upload:
            deploy.restore(self.remote, folder, state, self.stock, self.launcher)
        self.assertEqual(upload.call_count, 1)
        self.assertEqual(upload.call_args.args[1], {'btstack.original': self.stock})
        self.assertEqual(Path(deploy.TARGET).read_bytes(), self.stock)
        self.assertEqual(Path(deploy.LIBRARY).read_bytes(), older)

    def test_recovery_identifies_verified_saved_library(self):
        older = b'\x7fELF\x01\x01' + b'\0' * 12 + b'\x28\x00' + b'\0' * 32
        payloads = dict(self.payloads, **{'libbt_loader_probe.so': older})
        deploy.install(self.remote, self.folder, payloads)
        prior = self.folder / 'wireless-receiver.prior'
        prior.mkdir()
        for name in ('state.json', 'original.bin'):
            shutil.copyfile(self.folder / name, prior / name)
        for name, data in payloads.items():
            (prior / name).write_bytes(data)
        folder = self.recovery_folder()
        state = deploy.recover_session(self.remote, folder, self.payloads)
        self.assertEqual(state['recovered_library_source'], str(prior.resolve()))

    def test_recovery_rejects_mismatches_without_writes_or_state(self):
        installed = deploy.install(self.remote, self.folder, self.payloads)
        folder = self.recovery_folder()
        token = (installed['token'] + '\n').encode()
        cases = ((deploy.ORIGINAL, self.stock, b'wrong stock'),
                 (deploy.TARGET, self.launcher, b'foreign launcher'),
                 (deploy.LIBRARY, self.library, b'foreign library'),
                 (deploy.ARM, token, b'invalid token\n'),
                 (deploy.LOCK, None, b'f' * 32 + b'\n'))
        for path, previous, changed in cases:
            with self.subTest(path=path):
                Path(path).write_bytes(changed)
                with self.assertRaises(ValueError):
                    deploy.recover_session(self.remote, folder, self.payloads)
                self.assertFalse((folder / 'state.json').exists())
                self.assertEqual(Path(path).read_bytes(), changed)
                if previous is None:
                    Path(path).unlink()
                else:
                    Path(path).write_bytes(previous)
        Path(deploy.ARM).unlink()
        with self.assertRaisesRegex(ValueError, 'no valid installed'):
            deploy.recover_session(self.remote, folder, self.payloads)

    def test_recovery_rejects_changing_snapshot(self):
        deploy.install(self.remote, self.folder, self.payloads)
        folder = self.recovery_folder()
        snapshot = deploy.read_files(self.remote,
                                    [deploy.TARGET, deploy.ACTIVE, deploy.ORIGINAL,
                                     deploy.LIBRARY, deploy.ARM, deploy.LOCK],
                                    optional=(deploy.ARM, deploy.LOCK))
        changed = dict(snapshot, **{deploy.ARM: b'f' * 32 + b'\n'})
        with patch.object(deploy, 'read_files', side_effect=[snapshot, changed]):
            with self.assertRaisesRegex(ValueError, 'changed during capture'):
                deploy.recover_session(self.remote, folder, self.payloads)
        self.assertFalse((folder / 'state.json').exists())

    def test_install_and_restore_each_use_one_complete_bundle(self):
        with patch.object(self.remote, 'upload_bundle', wraps=self.remote.upload_bundle) as upload:
            with patch.object(self.remote, 'upload_new', side_effect=AssertionError('per-file upload')):
                state = deploy.install(self.remote, self.folder, self.payloads)
                self.assertEqual(upload.call_count, 1)
                self.assertEqual(set(upload.call_args.args[1]),
                                 {'bt_loader_launcher', 'libbt_loader_probe.so', 'bt_loader_probe.arm'})
                deploy.restore(self.remote, self.folder, state, self.stock, self.launcher)
                self.assertEqual(upload.call_count, 2)
                self.assertEqual(upload.call_args.args[1], {'btstack.original': self.stock})

    def test_legacy_firewall_session_refused_before_remote_actions(self):
        state = {'token': 'a' * 32, 'firewall_required': True}
        with patch.object(self.remote, 'run') as run, patch.object(self.remote, 'exists') as exists:
            with self.assertRaisesRegex(ValueError, 'Legacy wireless PF sessions'):
                deploy.restore(self.remote, self.folder, state, self.stock, self.launcher)
        run.assert_not_called()
        exists.assert_not_called()
        self.assertEqual(Path(deploy.TARGET).read_bytes(), self.stock)

    def test_customer_process_refused_before_writes(self):
        real_run = self.remote.run
        def customer(command, *args, **kwargs):
            if command.endswith(deploy.process_command()):
                return b'123 /eso/bin/PhoneCustomer/btstack\n'
            return real_run(command, *args, **kwargs)
        self.remote.run = customer
        with self.assertRaises(RuntimeError):
            deploy.install(self.remote, self.folder, self.payloads)
        self.assertFalse(Path(deploy.LOCK).exists())
        self.assertFalse(Path(deploy.ORIGINAL).exists())
        self.assertEqual(Path(deploy.TARGET).read_bytes(), self.stock)

    def test_reuse_restored_session_replaces_library_inode(self):
        state = deploy.install(self.remote, self.folder, self.payloads)
        deploy.restore(self.remote, self.folder, state, self.stock, self.launcher)
        second = self.folder / 'second'
        second.mkdir()
        with open(deploy.LIBRARY, 'rb') as old_inode:
            payloads = dict(self.payloads, **{'libbt_loader_probe.so': b'new library'})
            new_state = deploy.install(self.remote, second, payloads,
                                       (state, self.stock, self.library))
            self.assertEqual(old_inode.read(), self.library)
            self.assertEqual(Path(deploy.LIBRARY).read_bytes(), b'new library')
            self.assertNotEqual(state['token'], new_state['token'])
        deploy.restore(self.remote, second, new_state, self.stock, self.launcher)

    def test_reuse_identical_library_does_not_upload_or_replace(self):
        state = deploy.install(self.remote, self.folder, self.payloads)
        deploy.restore(self.remote, self.folder, state, self.stock, self.launcher)
        inode = Path(deploy.LIBRARY).stat().st_ino
        second = self.folder / 'identical'
        second.mkdir()
        uploaded = []
        real_upload = self.remote.upload_new
        def upload(path, data):
            uploaded.append(path)
            return real_upload(path, data)
        self.remote.upload_new = upload
        fresh = deploy.install(self.remote, second, self.payloads, (state, self.stock, self.library))
        self.assertEqual(Path(deploy.LIBRARY).stat().st_ino, inode)
        self.assertFalse(any(path.startswith(deploy.LIBRARY) for path in uploaded))
        self.assertTrue(Path(deploy.ARM).exists())
        deploy.restore(self.remote, second, fresh, self.stock, self.launcher)

    def test_automatic_reuse_matches_retained_library_instead_of_newest_restore(self):
        old = deploy.install(self.remote, self.folder, self.payloads)
        deploy.restore(self.remote, self.folder, old, self.stock, self.launcher)
        current_folder = self.folder / 'current'
        current_folder.mkdir()
        current_library = b'current library'
        payloads = dict(self.payloads, **{'libbt_loader_probe.so': current_library})
        current = deploy.install(self.remote, current_folder, payloads,
                                 (old, self.stock, self.library))
        deploy.restore(self.remote, current_folder, current, self.stock, self.launcher)
        # Restoring the older session updates its state, but retains the newer library.
        deploy.restore(self.remote, self.folder, old, self.stock, self.launcher)
        next_folder = self.folder / 'next'
        next_folder.mkdir()
        candidates = [(old, self.stock, self.library), (current, self.stock, current_library)]
        fresh = deploy.install(self.remote, next_folder, self.payloads,
                               reuse_candidates=candidates)
        self.assertNotIn(fresh['token'], (old['token'], current['token']))
        self.assertEqual(fresh['phase'], 'installed')
        self.assertEqual(Path(deploy.LIBRARY).read_bytes(), self.library)
        self.assertEqual((next_folder / 'libbt_loader_probe.so.original').read_bytes(), current_library)
        self.assertEqual((next_folder / 'bt_loader_probe.arm').read_bytes(),
                         (fresh['token'] + '\n').encode())
        deploy.restore(self.remote, next_folder, fresh, self.stock, self.launcher)

    def test_automatic_reuse_unknown_library_stops_before_state_or_writes(self):
        state = deploy.install(self.remote, self.folder, self.payloads)
        deploy.restore(self.remote, self.folder, state, self.stock, self.launcher)
        Path(deploy.LIBRARY).write_bytes(b'unknown library')
        second = self.folder / 'unknown'
        second.mkdir()
        with self.assertRaisesRegex(RuntimeError, 'No restored session matches.*sha256='):
            deploy.install(self.remote, second, self.payloads,
                           reuse_candidates=[(state, self.stock, self.library)])
        self.assertEqual(Path(deploy.TARGET).read_bytes(), self.stock)
        self.assertEqual(Path(deploy.LIBRARY).read_bytes(), b'unknown library')
        self.assertFalse(Path(deploy.LOCK).exists())
        self.assertFalse((second / 'state.json').exists())

    def test_automatic_reuse_matches_residual_arm_owner(self):
        state = {'phase': 'restored', 'target': self.remote.target, 'token': 'a' * 32}
        other = dict(state, token='b' * 32)
        snapshot = {deploy.ORIGINAL: self.stock, deploy.LIBRARY: self.library,
                    deploy.ARM: (other['token'] + '\n').encode()}
        candidates = [(state, self.stock, self.library), (other, self.stock, self.library)]
        self.assertEqual(deploy.matching_restored_session(self.remote.target, snapshot, candidates),
                         candidates[1])
        snapshot[deploy.ARM] = b'foreign\n'
        with self.assertRaisesRegex(RuntimeError, 'Foreign residual arm'):
            deploy.matching_restored_session(self.remote.target, snapshot, candidates)

    def test_automatic_reuse_refuses_foreign_target_or_backup(self):
        state = {'phase': 'restored', 'target': 'different', 'token': 'a' * 32}
        snapshot = {deploy.ORIGINAL: self.stock, deploy.LIBRARY: self.library, deploy.ARM: None}
        candidates = [(state, self.stock, self.library)]
        with self.assertRaisesRegex(RuntimeError, 'No restored session matches'):
            deploy.matching_restored_session(self.remote.target, snapshot, candidates)
        state['target'] = self.remote.target
        snapshot[deploy.ORIGINAL] = b'foreign stock'
        with self.assertRaisesRegex(RuntimeError, 'No restored session matches'):
            deploy.matching_restored_session(self.remote.target, snapshot, candidates)

    def test_reuse_removes_only_matching_residual_arm(self):
        state = deploy.install(self.remote, self.folder, self.payloads)
        deploy.restore(self.remote, self.folder, state, self.stock, self.launcher)
        second = self.folder / 'second'
        second.mkdir()
        Path(deploy.ARM).write_text('foreign\n')
        with self.assertRaises(RuntimeError):
            deploy.install(self.remote, second, self.payloads, (state, self.stock, self.library))
        self.assertEqual(Path(deploy.ARM).read_text(), 'foreign\n')
        self.assertFalse((second / 'state.json').exists())
        Path(deploy.ARM).write_text(state['token'] + '\n')
        fresh = deploy.install(self.remote, second, self.payloads, (state, self.stock, self.library))
        self.assertEqual(Path(deploy.ARM).read_text(), fresh['token'] + '\n')
        deploy.restore(self.remote, second, fresh, self.stock, self.launcher)

    def test_foreign_target_and_foreign_lock_are_not_overwritten(self):
        state = deploy.install(self.remote, self.folder, self.payloads)
        Path(deploy.TARGET).write_bytes(b'foreign')
        with self.assertRaises(RuntimeError):
            deploy.restore(self.remote, self.folder, state, self.stock, self.launcher)
        self.assertEqual(Path(deploy.TARGET).read_bytes(), b'foreign')
        Path(deploy.LOCK).write_text('foreign-token\n')
        with self.assertRaisesRegex(RuntimeError, 'Lock owner token: invalid format'):
            deploy.restore(self.remote, self.folder, state, self.stock, self.launcher)
        self.assertEqual(Path(deploy.LOCK).read_text(), 'foreign-token\n')

    def test_foreign_lock_reports_local_owner_without_mutation(self):
        state = deploy.install(self.remote, self.folder, self.payloads)
        owner = 'a' * 32
        other = self.folder.parent / (self.folder.name + '-owner')
        other.mkdir()
        try:
            (other / 'state.json').write_text(json.dumps(
                {'token': owner, 'target': state['target'], 'phase': 'prepared'}))
            Path(deploy.LOCK).write_text(owner + '\n')
            with self.assertRaises(RuntimeError) as caught:
                deploy.restore(self.remote, self.folder, state, self.stock, self.launcher)
            self.assertIn('Lock owner token: ' + owner, str(caught.exception))
            self.assertIn(str(other.resolve()), str(caught.exception))
            self.assertEqual(Path(deploy.LOCK).read_text(), owner + '\n')
            self.assertEqual(Path(deploy.TARGET).read_bytes(), self.launcher)
            self.assertEqual(Path(deploy.ARM).read_text(), state['token'] + '\n')
        finally:
            (other / 'state.json').unlink()
            other.rmdir()

    def test_restore_residual_lock_remounts_and_flushes_before_complete(self):
        state = deploy.install(self.remote, self.folder, self.payloads)
        deploy.restore(self.remote, self.folder, state, self.stock, self.launcher)
        Path(deploy.LOCK).write_text(state['token'] + '\n')
        Path(deploy.ARM).write_text(state['token'] + '\n')
        commands = []
        real_run = self.remote.run
        def tracking(command, *args, **kwargs):
            commands.append(command)
            return real_run(command, *args, **kwargs)
        self.remote.run = tracking
        deploy.restore(self.remote, self.folder, state, self.stock, self.launcher)
        mount_index = next(i for i, cmd in enumerate(commands) if 'mount -uw ' in cmd)
        arm_index = next(i for i, cmd in enumerate(commands) if 'rm -f ' + deploy.q(deploy.ARM) in cmd)
        self.assertLess(mount_index, arm_index)
        self.assertIn('; sync', commands[arm_index])
        self.assertFalse(Path(deploy.LOCK).exists())
        self.assertFalse(Path(deploy.ARM).exists())
        self.assertEqual(state['phase'], 'restored')

    def test_restore_release_failure_is_not_marked_complete(self):
        state = deploy.install(self.remote, self.folder, self.payloads)
        with patch.object(deploy, 'release', side_effect=RuntimeError('release failed')):
            with self.assertRaises(RuntimeError):
                deploy.restore(self.remote, self.folder, state, self.stock, self.launcher)
        self.assertEqual(json.loads((self.folder / 'state.json').read_text())['phase'], 'restore_verified')
        deploy.restore(self.remote, self.folder, state, self.stock, self.launcher)
        self.assertEqual(state['phase'], 'restored')

    def test_lost_commit_response_is_recoverable(self):
        real_run = self.remote.run
        def fail_after_rename(command, *args, **kwargs):
            result = real_run(command, *args, **kwargs)
            if 'mv -f ' in command:
                raise RuntimeError('simulated connection loss after rename')
            return result
        self.remote.run = fail_after_rename
        with self.assertRaises(RuntimeError):
            deploy.install(self.remote, self.folder, self.payloads)
        state = json.loads((self.folder / 'state.json').read_text())
        self.assertEqual(state['phase'], 'ready_to_replace')
        self.remote.run = real_run
        deploy.restore(self.remote, self.folder, state, self.stock, self.launcher)
        self.assertEqual(Path(deploy.TARGET).read_bytes(), self.stock)

    def test_batched_replace_checks_both_views_without_retrying_mutation(self):
        state = deploy.install(self.remote, self.folder, self.payloads)
        Path(deploy.LOCK).write_text(state['token'] + '\n')
        calls = []
        run = self.remote.run
        def tracking(command, *args, **kwargs):
            calls.append((command, kwargs.get('read_only', False)))
            # HU shell printf is unavailable.
            return run('printf() { return 127; }; ' + command, *args, **kwargs)
        self.remote.run = tracking
        deploy.replace(self.remote, state, self.launcher, self.stock)
        self.assertEqual(len(calls), 3)  # LocalRemote.read is local; production adds one SSH read.
        commit, retry = calls[-1]
        self.assertIn('mv -f ', commit)
        self.assertFalse(retry)
        self.assertEqual(commit.count('cat ' + deploy.q(deploy.TARGET) + ';'), 2)

    def test_batch_truncation_and_wrong_bytes_fail(self):
        state = {'token': 'a' * 32}
        Path(deploy.LOCK).write_text(state['token'] + '\n')
        with self.assertRaises(RuntimeError):
            deploy.verify_batch(self.remote, state, [(deploy.TARGET, b'wrong')])
        run = self.remote.run
        self.remote.run = lambda *args, **kw: run(*args, **kw)[:-1]
        with self.assertRaises(RuntimeError):
            deploy.verify_batch(self.remote, state, [(deploy.TARGET, self.stock)])

    def test_backup_change_blocks_batched_commit(self):
        state = deploy.install(self.remote, self.folder, self.payloads)
        Path(deploy.LOCK).write_text(state['token'] + '\n')
        Path(deploy.ORIGINAL).write_bytes(b'foreign')
        with self.assertRaises(RuntimeError):
            deploy.replace(self.remote, state, self.launcher, self.stock)
        self.assertEqual(Path(deploy.TARGET).read_bytes(), self.launcher)

    def test_batch_refuses_symlink(self):
        state = {'token': 'a' * 32}
        Path(deploy.LOCK).write_text(state['token'] + '\n')
        Path(deploy.ORIGINAL).symlink_to(deploy.TARGET)
        with self.assertRaises(RuntimeError):
            deploy.verify_batch(self.remote, state, [(deploy.ORIGINAL, self.stock)])

    def test_stale_or_mismatched_capture_does_not_pass(self):
        token = 'a' * 32
        log = ('bt_loader_probe=v1\ntoken=%s\npid=123\npreload_restored=1\n'
               'bt_symbol_match=1\ncm_symbol_match=1\ncomplete sdk_calls=0\n' % token).encode()
        process = ('123 ' + deploy.ORIGINAL + '\n').encode()
        self.assertTrue(deploy.summarize_hook_load(log, process, {'token': token})[0])
        self.assertTrue(deploy.summarize_hook_load(log, b'123 /eso/bin/apps/btstack\n', {'token': token})[0])
        empty_okay, empty_summary = deploy.summarize_hook_load(b'', process, {'token': token})
        self.assertFalse(empty_okay)
        self.assertIn('constructor_log_missing_or_empty', empty_summary)
        for body, processes in ((log, b''), (log, process * 2),
                                (log.replace(b'bt_symbol_match=1', b'bt_symbol_match=0'), process),
                                (log + b'pid=123\n', process), (log[:-1], b'124 elsewhere\n')):
            self.assertFalse(deploy.summarize_hook_load(body, processes, {'token': token})[0])


class NativeLoaderTest(unittest.TestCase):
    def test_repeatable_constructor_pid_argv_environment_and_safe_logs(self):
        with tempfile.TemporaryDirectory() as directory:
            folder = Path(directory)
            lib, orig, log, launcher = [folder / n for n in ('probe.so', 'stock', 'log', 'launcher')]
            arm_dir = folder / 'read-only-app'
            arm_dir.mkdir()
            arm = arm_dir / 'arm'
            source = ROOT / 'src'
            worker = folder / 'worker.c'
            worker.write_text('int bt_phone_events_init(const char *token) { (void)token; return -1; }\n')
            shim = folder / 'positive-fcntl.o'
            subprocess.run(['cc', '-c', str(ROOT / 'tests/positive_fcntl_shim.c'),
                            '-o', str(shim)], check=True)
            subprocess.run(['cc', '-std=c99', '-Wall', '-Wextra', '-Werror', '-shared', '-fPIC',
                            '-Dfcntl=cp_positive_fcntl', str(shim),
                            '-DBT_LOADER_LOG=' + json.dumps(str(log)), str(source / 'hook_btstack/bt_preload.c'),
                            str(worker), str(source / 'common/async_log.c'),
                            '-pthread', '-o', str(lib)], check=True)
            subprocess.run(['cc', '-std=c99', '-Wall', '-Wextra', '-Werror',
                            '-DBT_LOADER_ORIGINAL=' + json.dumps(str(orig)),
                            '-DBT_LOADER_LIBRARY=' + json.dumps(str(lib)),
                            '-DBT_LOADER_ARM=' + json.dumps(str(arm)),
                            '-DBT_LOADER_HOOK_LOG=' + json.dumps(str(log)),
                            '-DBT_LOADER_WORKER_LOG=' + json.dumps(str(folder / 'worker.log')),
                            '-DBT_LOADER_LAUNCH_LOG=' + json.dumps(str(folder / 'launcher.log')),
                            str(source / 'bt_loader_launcher/bt_loader_launcher.c'), '-o', str(launcher)], check=True)
            fixture = folder / 'stock.c'
            fixture.write_text('''#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
int main(int argc, char **argv) {
    if (getenv("BT_LOADER_TOKEN") && !dlopen(getenv("TEST_LIBRARY"), RTLD_NOW)) return 20;
    printf("pid=%ld\\narg=%s\\npreload=%s\\ntoken=%s\\n", (long)getpid(),
           argc > 1 ? argv[1] : "", getenv("LD_PRELOAD") ? getenv("LD_PRELOAD") : "unset",
           getenv("BT_LOADER_TOKEN") ? getenv("BT_LOADER_TOKEN") : "unset");
    return 0;
}
''')
            subprocess.run(['cc', str(fixture), '-o', str(orig)], check=True)
            env = dict(os.environ, TEST_LIBRARY=str(lib), LD_PRELOAD='')
            arm.write_text('a' * 32 + '\n')
            arm_dir.chmod(0o555)
            process = subprocess.Popen([str(launcher), 'btstack argument'], stdout=subprocess.PIPE,
                                       stderr=subprocess.PIPE, env=env)
            try:
                stdout, stderr = process.communicate(timeout=5)
            finally:
                arm_dir.chmod(0o755)
            self.assertEqual(process.returncode, 0, stderr)
            self.assertIn(('pid=%d\n' % process.pid).encode(), stdout)
            self.assertIn(b'arg=btstack argument\npreload=\ntoken=unset\n', stdout)
            self.assertTrue(arm.exists())
            self.assertFalse((folder / ('consumed.' + 'a' * 32)).exists())
            self.assertIn('preload_exec errno=0', (folder / 'launcher.log').read_text())
            text = log.read_text()
            self.assertIn('token=' + 'a' * 32, text)
            self.assertIn('complete sdk_calls=0', text)
            subprocess.run([str(launcher)], env=env, check=True, capture_output=True)
            self.assertEqual((folder/'log.previous').read_text(), text)
            self.assertIn('token=' + 'a' * 32, log.read_text())
            log.unlink()
            # Old persistent markers must not prevent a fresh launch after reboot.
            (folder / ('consumed.' + 'a' * 32)).touch()
            (folder / 'launcher.log').unlink()
            subprocess.run([str(launcher)], env=env, check=True, capture_output=True)
            self.assertTrue(log.exists())
            self.assertIn('armed_repeatable', (folder / 'launcher.log').read_text())
            log.unlink()
            victim = folder / 'victim'
            victim.write_text('untouched')
            log.symlink_to(victim)
            arm.write_text('b' * 32 + '\n')
            subprocess.run([str(launcher)], env=env, check=True, capture_output=True)
            self.assertEqual(victim.read_text(), 'untouched')
            # Invalid arming data and an unavailable library must leave stock usable.
            arm.write_text('malformed\n')
            result = subprocess.run([str(launcher)], env=env, check=True, capture_output=True)
            self.assertIn(b'token=unset', result.stdout)
            self.assertEqual(arm.read_text(), 'malformed\n')
            lib.unlink()
            arm.write_text('c' * 32 + '\n')
            result = subprocess.run([str(launcher)], env=env, check=True, capture_output=True)
            self.assertIn(b'token=unset', result.stdout)
            self.assertTrue(arm.exists())


if __name__ == '__main__':
    unittest.main()
