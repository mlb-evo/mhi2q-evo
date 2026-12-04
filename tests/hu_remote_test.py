"""Regression coverage for shared HU transport; no actual SSH calls."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import re
import shutil
import unittest
from unittest.mock import patch, Mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
import hu_remote as m


class RemoteTest(unittest.TestCase):
    def test_readonly_script_uses_short_argv_and_preserves_binary_output(self):
        command = 'echo snapshot\n' + '# saved diagnostic\n' * 600
        result = subprocess.CompletedProcess([], 0, b'\x00\xffcomplete', b'')
        with patch.object(m.subprocess, 'run', return_value=result) as run:
            self.assertEqual(m.Remote('fixture').run(command, read_only=True), b'\x00\xffcomplete')
        argv = run.call_args.args[0]
        self.assertEqual(argv[-1], 'sh -s')
        self.assertNotIn(command, argv)
        self.assertEqual(run.call_args.kwargs['input'], ('set -eu\n' + command + '\n').encode())

    def test_failed_diagnostic_output_is_saved_privately(self):
        import btstack_deploy
        result = subprocess.CompletedProcess([], 134, b'PRIVATE-PARTIAL\x00', b'diagnostic failed')
        with tempfile.TemporaryDirectory() as directory:
            folder = Path(directory)
            with patch.object(m.subprocess, 'run', return_value=result) as run:
                with self.assertRaises(m.RemoteCommandError) as raised:
                    btstack_deploy.LoggedRemote('fixture', folder).run('echo snapshot', read_only=True)
            self.assertEqual(run.call_count, 1)
            self.assertEqual(raised.exception.stdout, b'PRIVATE-PARTIAL\x00')
            captured = next(folder.glob('ssh-failure-*.stdout'))
            self.assertEqual(captured.read_bytes(), b'PRIVATE-PARTIAL\x00')
            self.assertEqual(captured.stat().st_mode & 0o777, 0o600)
            self.assertNotIn('PRIVATE-PARTIAL', (folder/'ssh-commands.log').read_text())

    def test_bundle_one_upload_one_recursive_readback(self):
        for corrupt in (False, True):
            with tempfile.TemporaryDirectory() as directory:
                remote = m.Remote('fixture')
                calls = []
                def transfer(argv, **kwargs):
                    calls.append(argv)
                    self.assertEqual(argv[:2], ['scp', '-O'])
                    self.assertIn('-r', argv)
                    if len(calls) == 1:
                        bundle = Path(argv[-2])
                        self.assertTrue((bundle / 'install_payload.sh').is_file())
                        self.assertEqual(argv[-1], 'fixture:/mnt/app/root/hooks/')
                    else:
                        bundle = next(p for p in Path(directory).glob('wcp-bundle-*')
                                      if not p.name.endswith('-readback'))
                        self.assertEqual(argv[-2], 'fixture:/mnt/app/root/hooks/' + bundle.name)
                        copied = Path(argv[-1]) / bundle.name
                        shutil.copytree(bundle, copied)
                        if corrupt:
                            (copied / 'library').write_bytes(b'wrong')
                    return subprocess.CompletedProcess(argv, 0)
                with patch.object(remote, 'run') as run, patch.object(m.subprocess, 'run', side_effect=transfer):
                    if corrupt:
                        with self.assertRaisesRegex(RuntimeError, 'readback mismatch'):
                            remote.upload_bundle(directory, {'library': b'\x00\xff'})
                    else:
                        result = remote.upload_bundle(directory, {'library': b'\x00\xff'})
                        self.assertTrue(result['library'].endswith('/library'))
                    self.assertEqual(len(calls), 2)
                    self.assertNotIn('mkdir', run.call_args.args[0])

    def test_bundle_failed_upload_never_reads_back_or_retries(self):
        with tempfile.TemporaryDirectory() as directory:
            remote = m.Remote('fixture')
            with patch.object(remote, 'run'), patch.object(m.subprocess, 'run',
                    side_effect=subprocess.CalledProcessError(1, 'scp')) as transfer:
                with self.assertRaisesRegex(RuntimeError, 'no retry or per-file fallback'):
                    remote.upload_bundle(directory, {'library': b'full payload'})
                self.assertEqual(transfer.call_count, 1)

    def test_snapshot_preserves_binary_empty_and_missing(self):
        remote = Mock()
        def run(command, read_only):
            self.assertTrue(read_only)
            marker = re.search(r'HU_FILES_[0-9a-f]+', command)[0]
            return ('\n' + marker + '\n').encode().join([
                b'PRESENT\n\x00\xff\n', b'PRESENT\n', b'ABSENT\n', b''])
        remote.run.side_effect = run
        self.assertEqual(m.read_files(remote, ['/binary', '/empty', '/absent'], optional=('/absent',)),
                         {'/binary': b'\x00\xff\n', '/empty': b'', '/absent': None})
        self.assertEqual(remote.run.call_count, 1)

    def test_snapshot_rejects_truncated_or_unexpected_records(self):
        for raw in (b'', b'PRESENT\nx', b'junk'):
            remote = Mock()
            remote.run.return_value = raw
            with self.assertRaises(RuntimeError):
                m.read_files(remote, ['/file'])

    def test_snapshot_refuses_symlinks_and_runs_without_printf(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'data'
            path.write_bytes(b'\x00\xff')
            link = Path(directory) / 'link'
            link.symlink_to(path)
            remote = Mock()
            def run(command, read_only):
                return subprocess.check_output(['sh', '-eu', '-c',
                                                'printf() { exit 99; }; ' + command], stderr=subprocess.PIPE)
            remote.run.side_effect = run
            self.assertEqual(m.read_files(remote, [str(path)])[str(path)], b'\x00\xff')
            with self.assertRaises(subprocess.CalledProcessError):
                m.read_files(remote, [str(link)], optional=(str(link),))

    def test_ssh_option_target_rejected(self):
        with self.assertRaises(ValueError):
            m.Remote('-oProxyCommand=bad')

    def test_banner_does_not_hide_exit_and_command(self):
        result = subprocess.CompletedProcess([], 1, b'', b'Audi MMI banner\n')
        with patch.object(m.subprocess, 'run', return_value=result):
            with self.assertRaises(RuntimeError) as raised:
                m.Remote('mmi').run('test -f /missing')
        self.assertIn('exit=1', str(raised.exception))
        self.assertIn('test -f /missing', str(raised.exception))

    def test_read_retries_discard_partial_bytes(self):
        failed = subprocess.CompletedProcess([], 255, b'partial', b'timeout')
        success = subprocess.CompletedProcess([], 0, b'complete', b'banner')
        with patch.object(m.subprocess, 'run', side_effect=[failed, success]) as run, \
                patch.object(m.time, 'sleep'):
            self.assertEqual(m.Remote('mmi').read('/file'), b'complete')
            self.assertEqual(run.call_count, 2)

    def test_read_timeout_retries_are_bounded(self):
        with patch.object(m.subprocess, 'run', side_effect=subprocess.TimeoutExpired('ssh', 180)) as run, \
                patch.object(m.time, 'sleep'):
            with self.assertRaisesRegex(RuntimeError, 'after 3 attempt'):
                m.Remote('mmi').read('/file')
            self.assertEqual(run.call_count, 3)

    def test_mutation_never_retried_even_on_disconnect(self):
        for error in [subprocess.CompletedProcess([], 255, b'', b'timeout'),
                      subprocess.TimeoutExpired('ssh', 180)]:
            with self.subTest(error=type(error).__name__):
                kwargs = {'side_effect': error} if isinstance(error, Exception) else {'return_value': error}
                with patch.object(m.subprocess, 'run', **kwargs) as run:
                    with self.assertRaises(RuntimeError):
                        m.Remote('mmi').upload_new('/stage', b'payload')
                    self.assertEqual(run.call_count, 1)

    def test_remote_file_error_not_retried(self):
        with patch.object(m.subprocess, 'run', return_value=
                          subprocess.CompletedProcess([], 1, b'', b'missing file')) as run:
            with self.assertRaises(RuntimeError):
                m.Remote('mmi').read('/file')
            self.assertEqual(run.call_count, 1)

    def test_save_state_replaces_existing_json(self):
        with tempfile.TemporaryDirectory() as directory:
            folder = Path(directory)
            m.save_state(folder, {'phase': 'prepared'})
            m.save_state(folder, {'phase': 'installed'})
            self.assertEqual(json.loads((folder / 'state.json').read_text()),
                             {'phase': 'installed'})
            self.assertFalse((folder / 'state.new').exists())


if __name__ == '__main__':
    unittest.main()
