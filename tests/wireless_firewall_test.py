"""Host-only PF replacement and repository-original rollback; no HU connections."""
import json
from pathlib import Path
import re
import sys
import subprocess
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
import wireless_firewall as pf

STOCK = (b'wlan_if = "uap0"\nblock in quick on $wlan_if from <blacklist>\n' +
         pf.BLOCK + b'pass out quick on $wlan_if all keep state\n')
BOOT = b'cp -r /mnt/system/etc /ramdisk/etc\nln -Ps /ramdisk/etc /etc\n/armle/sbin/pfctl -ef /etc/pf.conf\n'


class FirewallTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.folder = self.root / 'session'
        self.folder.mkdir()
        self.target = self.root / 'pf.conf'
        self.target.write_bytes(STOCK)
        self.target.chmod(0o640)
        change = patch.object(pf, 'STOCK_SHA', pf.sha(STOCK))
        change.start()
        self.addCleanup(change.stop)
        self.modified = pf.patch_config(STOCK)
        configs = self.root / 'configs'
        configs.mkdir()
        for name in pf.PROFILES:
            (configs/name).write_bytes(self.modified)
            (configs/(name+'.original')).write_bytes(STOCK)
        change = patch.object(pf, 'CONFIG_DIR', configs)
        change.start();self.addCleanup(change.stop)

    def test_scoped_wlan_and_wired_rules_before_quick_blocks(self):
        added = self.modified.split(b'# BEGIN WCP')[1].split(b'# END WCP')[0]
        self.assertEqual(added.count(b'pass in quick'), 4)
        self.assertEqual(added.count(b'on carplay0 inet6'), 2)
        self.assertEqual(added.count(b'from fe80::/10 to fe80::/10'), 2)
        self.assertIn(b'port { 42104, 42112 }', added)
        self.assertIn(b'port { 42106, 42107, 42108, 42109, 42114, 42115, 42116, 42117, 42118, 42119, 42120, 42121, 42122, 42123 }', added)
        self.assertIn(b'port { 42100, 42101, 42102, 42104, 42105, 42112 }', added)
        self.assertIn(b'port { 42103, 42106, 42107, 42108, 42109, 42110, 42111, 42114, 42115, 42116, 42117, 42118, 42119, 42120, 42121, 42122, 42123 }', added)
        self.assertEqual(added.count(b'from ($wlan_if:network) to ($wlan_if)'), 2)
        start = self.modified.index(b'# BEGIN WCP')
        end = self.modified.index(b'\n', self.modified.index(b'# END WCP')) + 1
        self.assertEqual(self.modified[:start] + self.modified[end:], STOCK)
        self.assertLess(self.modified.index(b'<blacklist>'), start)
        self.assertLess(start, self.modified.index(pf.BLOCK))
        with self.assertRaises(ValueError):
            pf.patch_config(STOCK + b'# foreign edit\n')

    def remote(self, initial):
        root = self.root / 'hu'
        (root / 'net/mmx/mnt/system/etc').mkdir(parents=True)
        (root / 'tmp').mkdir()
        parser = root / pf.PFCTL.lstrip('/')
        parser.parent.mkdir(parents=True)
        parser.write_text('#!/bin/sh\nexit 0\n')
        parser.chmod(0o755)
        for name in pf.PROFILES:
            (root / 'net/mmx/mnt/system/etc' / name).write_bytes(initial)
        class LocalRemote:
            calls = []
            fail_commit = False
            corrupt_readback = False
            corrupt_stage = False
            fail_rollback = False
            lose_lock = False
            def run(inner, command, data=None, read_only=False):
                for missing in ('printf', 'mkdir', 'cmp', 'cksum', 'dirname'):
                    self.assertIsNone(re.search(r'\b' + missing + r'\b', command))
                inner.calls.append((command, read_only))
                if inner.fail_rollback and '.wcp-restore.' in command and data is not None:
                    raise RuntimeError('Injected rollback upload failure')
                if inner.fail_commit and 'mv -f ' in command:
                    command = re.sub(r'(mv -f [^;]+;)', r'\1 false;', command, count=1)
                    inner.fail_commit = False
                if inner.corrupt_stage and ' -n -R -f ' in command:
                    stage = next(path for path in (root/'net/mmx/mnt/system/etc').glob('pf.conf.wcp-new.*'))
                    stage.write_bytes(b'corrupt stage\n')
                    inner.corrupt_stage = False
                if inner.lose_lock and ' -n -R -f ' in command:
                    command += '; echo another > /tmp/carplay_video_auto.install-lock'
                    inner.lose_lock = False
                if inner.corrupt_readback and 'mv -f ' in command:
                    command += '; echo corrupt > ' + pf.TARGET
                    inner.corrupt_readback = False
                command = re.sub(r'(?<![a-zA-Z0-9/])/(?:net|mnt|tmp)/',
                                 lambda match: str(root) + match[0], command)
                command = command.replace('mount -uw', 'true').replace('mount -ur', 'true')
                result = subprocess.run(['sh', '-eu', '-c', command], input=data,
                                        capture_output=True)
                if result.returncode:
                    raise RuntimeError(result.stderr.decode() or 'Injected commit failure')
                return result.stdout
            def upload_new(inner, path, data):
                inner.run('(set -C; cat > ' + pf.q(path) + ')', data)
                self.assertEqual(inner.run('cat ' + pf.q(path), read_only=True), data)
        return LocalRemote(), root

    def prepare(self, remote):
        with patch.object(pf, 'PROFILES', {name: pf.sha(STOCK) for name in pf.PROFILES}):
            pf.prepare(remote, self.folder)

    def test_foreign_profiles_replaced_without_downloads_or_session_copies(self):
        remote, root = self.remote(b'foreign policy\n')
        self.prepare(remote)
        state = json.loads((self.folder / pf.PLAN).read_text())
        self.assertEqual(state['phase'], 'standard')
        for name in pf.PROFILES:
            self.assertEqual((root / 'net/mmx/mnt/system/etc' / name).read_bytes(), self.modified)
        self.assertNotIn('capture',state)
        self.assertEqual(state['rollback'],'repository-originals')
        self.assertFalse((pf.CONFIG_DIR/'captures').exists())
        self.assertEqual(list(self.folder.iterdir()),[self.folder/pf.PLAN])
        commit = next(i for i,(command,_) in enumerate(remote.calls) if 'mv -f ' in command)
        for command,_ in remote.calls[:commit]:
            self.assertNotIn('cp -p ',command)
            for name in pf.PROFILES:
                self.assertNotIn('cat '+str(Path(pf.TARGET).parent/name)+';',command)
        self.assertFalse((root / 'tmp/carplay_video_auto.install-lock').exists())
        self.assertFalse(list(root.rglob('*.wcp-*')))

    def test_already_standard_is_replaced_from_repository_without_current_download(self):
        remote, root = self.remote(self.modified)
        self.prepare(remote)
        self.assertTrue(any('mount -uw' in command for command,_ in remote.calls))
        self.assertTrue(any('mv -f' in command for command,_ in remote.calls))
        self.assertFalse((root / 'tmp/carplay_video_auto.install-lock').exists())

    def test_commit_failure_rolls_back_all_profiles(self):
        remote, root = self.remote(b'foreign policy\n')
        remote.fail_commit = True
        with self.assertRaises(RuntimeError):
            self.prepare(remote)
        for name in pf.PROFILES:
            self.assertEqual((root / 'net/mmx/mnt/system/etc' / name).read_bytes(), STOCK)
        self.assertEqual(json.loads((self.folder / pf.PLAN).read_text())['phase'], 'rolled-back')
        self.assertFalse(list(root.rglob('*.wcp-*')))
        self.assertFalse((root / 'tmp/carplay_video_auto.install-lock').exists())

    def test_installed_readback_failure_rolls_back(self):
        remote, root = self.remote(b'foreign policy\n')
        remote.corrupt_readback = True
        with self.assertRaisesRegex(ValueError, 'installed-byte'):
            self.prepare(remote)
        for name in pf.PROFILES:
            self.assertEqual((root / 'net/mmx/mnt/system/etc' / name).read_bytes(), STOCK)

    def test_failed_repository_rollback_retains_lock_and_transaction_files(self):
        remote, root = self.remote(STOCK)
        remote.fail_commit = True
        remote.fail_rollback = True
        with self.assertRaisesRegex(RuntimeError, 'rollback upload failure'):
            self.prepare(remote)
        self.assertEqual(json.loads((self.folder / pf.PLAN).read_text())['phase'], 'rollback-failed')
        self.assertTrue((root / 'tmp/carplay_video_auto.install-lock').exists())
        self.assertTrue(list(root.rglob('*.wcp-new.*')))

    def test_filter_syntax_failure_leaves_profiles_untouched(self):
        remote, root = self.remote(STOCK)
        (root / pf.PFCTL.lstrip('/')).write_text('#!/bin/sh\nexit 1\n')
        with self.assertRaises(RuntimeError):
            self.prepare(remote)
        for name in pf.PROFILES:
            self.assertEqual((root / 'net/mmx/mnt/system/etc' / name).read_bytes(), STOCK)
        self.assertFalse(list(root.rglob('*.wcp-*')))
        self.assertFalse((root / 'tmp/carplay_video_auto.install-lock').exists())

    def test_corrupt_stage_is_rejected_before_replacement(self):
        remote, root = self.remote(STOCK)
        remote.corrupt_stage = True
        with self.assertRaisesRegex(ValueError, 'stage changed'):
            self.prepare(remote)
        self.assertEqual((root / pf.TARGET.lstrip('/')).read_bytes(), STOCK)
        self.assertFalse(any('mv -f ' in command for command, _ in remote.calls))
        self.assertFalse((root / 'tmp/carplay_video_auto.install-lock').exists())

    def test_canonical_original_integrity_required_before_remote_actions(self):
        remote,root=self.remote(STOCK)
        (pf.CONFIG_DIR/'pf.conf.original').write_bytes(b'foreign original\n')
        with self.assertRaises(ValueError):self.prepare(remote)
        self.assertEqual(remote.calls,[])

    def test_existing_lock_is_preserved(self):
        remote, root = self.remote(STOCK)
        lock = root / 'tmp/carplay_video_auto.install-lock'
        lock.write_text('another installer')
        with self.assertRaises(RuntimeError):
            self.prepare(remote)
        self.assertEqual(lock.read_text(), 'another installer')
        for name in pf.PROFILES:
            self.assertEqual((root / 'net/mmx/mnt/system/etc' / name).read_bytes(), STOCK)

    def test_lost_lock_prevents_commit_and_preserves_foreign_lock(self):
        remote, root = self.remote(STOCK)
        remote.lose_lock = True
        with self.assertRaises(RuntimeError):
            self.prepare(remote)
        self.assertEqual((root / 'tmp/carplay_video_auto.install-lock').read_text(), 'another\n')
        self.assertFalse(any('mv -f ' in command for command, _ in remote.calls))
        for name in pf.PROFILES:
            self.assertEqual((root / 'net/mmx/mnt/system/etc' / name).read_bytes(), STOCK)


if __name__ == '__main__':
    unittest.main()
