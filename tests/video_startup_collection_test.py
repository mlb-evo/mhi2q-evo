"""Read-only startup snapshots with the established HU utility restrictions."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]


class CollectionTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.folder = Path(self.temp.name)
        self.hooks = self.folder/'hooks'
        self.hooks.mkdir()
        self.boot = self.folder/'boot'
        self.boot.mkdir()
        self.runtime = self.folder/'runtime-config'
        self.installed = self.folder/'installed-config'
        self.runtime.mkdir()
        self.installed.mkdir()
        self.bin = self.folder/'bin'
        self.bin.mkdir()
        # Fail noisily if a collector regresses to any unavailable HU utility.
        for name in ('printf', 'dirname', 'cksum', 'cmp', 'mkdir'):
            self.command(name, 'echo FORBIDDEN-'+name+' >&2\nexit 99\n')
        # Apply the missing printf constraint to separate FD-reader shells too.
        self.command('sh', '''if [ "$1" = -c ]; then
    reader_source=$2
    shift 2
    exec /bin/sh -c 'printf() { echo FORBIDDEN-printf >&2; return 99; };\n'"$reader_source" "$@"
fi
exec /bin/sh "$@"
''')
        self.command('pidin', 'echo "123 /mnt/app/root/hooks/carplay_video_service"\n')
        self.command('mount', 'echo "app read-only; persist read-write"\n')
        text = (ROOT/'scripts/collect_video_startup.sh').read_text()
        for original, replacement in (
            ('/mnt/app/root/hooks', self.hooks),
            ('/mnt/system/etc/eso/production', self.installed),
            ('/etc/eso/production', self.runtime),
            ('/etc/boot', self.folder/'firmware-boot'),
            ('/dev/name/local', self.folder/'names'),
            ('/proc/', self.folder/'proc'),
            ('/tmp/', str(self.boot)+'/'),
        ):
            text = text.replace(original, str(replacement))
        self.script = self.folder/'snapshot.sh'
        # macOS sh has a builtin printf, whereas the tested HU cannot execute it.
        self.script.write_text('printf() { echo FORBIDDEN-printf >&2; return 99; }\n'+text)

    def command(self, name, body):
        path = self.bin/name
        path.write_text('#!/bin/sh\n'+body)
        path.chmod(0o755)

    def collect(self):
        # Snapshot must not create even a log, marker or lock on the HU.
        def files():
            return {str(p): p.read_bytes() for p in self.folder.rglob('*') if p.is_file()}
        before = files()
        paths_before = sorted(str(p) for p in self.folder.rglob('*'))
        result = subprocess.run(['sh', str(self.script)], capture_output=True, text=True,
                                env={**os.environ, 'PATH':str(self.bin)+':/usr/bin:/bin'},
                                timeout=10)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertNotIn('FORBIDDEN-', result.stdout+result.stderr)
        self.assertEqual(before, files())
        self.assertEqual(paths_before, sorted(str(p) for p in self.folder.rglob('*')))
        return result.stdout

    def test_missing_gates_and_dependencies_are_explicit(self):
        output = self.collect()
        self.assertIn('ENABLE absent: supervisor skips launch', output)
        self.assertIn('STOP absent', output)
        self.assertIn('DEPENDENCY missing-or-not-regular', output)
        self.assertIn('CONFIG unreadable', output)
        self.assertIn('LOG absent', output)

    def test_full_config_runtime_difference_and_startup_evidence(self):
        (self.hooks/'carplay_video_auto.enabled').touch()
        (self.boot/'carplay_supervisor.stop').touch()
        (self.boot/'carplay_video_service.pid').write_text('999999999\n')
        (self.boot/'carplay_video_start.log').write_text('video startup: skip stop-marker-present\n')
        (self.hooks/'carplay_video_supervisor.sh').write_text('#!/bin/sh\nexec service\n')
        for name in ('carplay_video_service', 'carplay_video_decoder', 'dmdt_capture'):
            path = self.hooks/name
            path.write_text('fixture')
            path.chmod(0o755)
        (self.runtime/'framework.json').write_text('{"procs": [{"name": "stock"}]}\n')
        (self.installed/'framework.json').write_text(
            '{"procs": [{"name": "carplay_video_service", "exec": "wrapper", "id": 360}]}\n')
        output = self.collect()
        self.assertIn('ENABLE present', output)
        self.assertIn('STOP present: supervisor skips launch', output)
        self.assertIn('DEPENDENCY not-executable '+str(self.hooks/'carplay_video_supervisor.sh'), output)
        self.assertIn('DEPENDENCY ready '+str(self.hooks/'carplay_video_service'), output)
        self.assertIn('PIDFILE process absent (stale pidfile)', output)
        self.assertIn('"name": "stock"', output)
        self.assertIn('"exec": "wrapper", "id": 360', output)
        self.assertIn('video startup: skip stop-marker-present', output)

    def test_source_reader_opens_exact_config_read_only_and_keeps_collecting(self):
        # Simulate pidin inspecting the inherited read-only FD, rather than
        # treating canned pidin output as evidence about real QNX ownership.
        self.command('pidin', '''case "$*" in
    *" fds")
        if [ "$2" = servicemgrmibhigh ]; then exit 1; fi
        echo "MOCK source reader pid=$2"
        cat <&3
        ;;
    *) echo "MOCK process inventory";;
esac
''')
        runtime = '{"source": "runtime", "procs": []}\n'
        installed = '{"source": "persistent", "procs": []}\n'
        (self.runtime/'framework.json').write_text(runtime)
        (self.installed/'framework.json').write_text(installed)
        output = self.collect()
        self.assertEqual(output.count(runtime), 2)
        self.assertEqual(output.count(installed), 2)
        self.assertIn('CONFIG source FD 3: '+str(self.runtime/'framework.json'), output)
        self.assertIn('CONFIG source unavailable: '+str(self.runtime/'dsistartup.json'), output)
        self.assertIn('CONFIG source reader completed', output)
        self.assertIn('=== mount state ===', output)

    def test_full_startup_preserves_function_and_mode_specific_call_site(self):
        firmware_boot = self.folder/'firmware-boot'
        firmware_boot.mkdir()
        source = ('move_etc_to_ramdisk() { echo fixture; }\n'
                  'normal_startup() { start_framework; }\n'
                  'swdl_startup() { move_etc_to_ramdisk; start_framework; }\n')
        (firmware_boot/'startup.sh').write_text(source)
        output = self.collect()
        self.assertIn(source, output)
        self.assertIn('=== SCRIPT '+str(firmware_boot/'startup.sh')+' ===', output)

    def test_failed_fd_inspection_is_explicit_and_does_not_abort_snapshot(self):
        (self.runtime/'framework.json').write_text('{"procs": []}\n')
        self.command('pidin', '''case "$*" in
    *" fds") echo "MOCK denied FD inspection" >&2; exit 1;;
    *) echo "MOCK process inventory";;
esac
''')
        output = self.collect()
        self.assertIn('MOCK denied FD inspection', output)
        self.assertIn('CONFIG source reader failed: '+str(self.runtime/'framework.json'), output)
        self.assertNotIn('CONFIG source reader completed', output)
        self.assertIn('=== mount state ===', output)

    def test_main_collector_wires_snapshot_and_system_event_extraction(self):
        project = self.folder/'project'
        scripts = project/'scripts'
        scripts.mkdir(parents=True)
        for name in ('collect_airplay_video.sh', 'collect_video_startup.sh'):
            (scripts/name).write_text((ROOT/'scripts'/name).read_text())
        self.command('scp', 'exit 1\n')
        ssh = self.bin/'ssh'
        ssh.write_text('#!'+sys.executable+'\n'
                       'import sys\n'
                       'text = sys.stdin.read()\n'
                       'if "=== video startup time ===" in text:\n'
                       '    print("STARTUP-SNAPSHOT")\n'
                       'else:\n'
                       '    print("unrelated system event")\n'
                       '    print("servicemgr procstart carplay_video_service failed")\n')
        ssh.chmod(0o755)
        # The main collector runs on the Mac, where mkdir is available. Apply
        # unavailable-utility shims only to the remote snapshot tests above.
        host_bin = self.folder/'host-bin'
        host_bin.mkdir()
        for name in ('ssh', 'scp'):
            (host_bin/name).symlink_to(self.bin/name)
        result = subprocess.run(['bash', str(scripts/'collect_airplay_video.sh')],
                                capture_output=True, text=True, timeout=10,
                                env={**os.environ, 'PATH':str(host_bin)+':'+
                                     str(Path(sys.executable).parent)+':/usr/bin:/bin'})
        self.assertEqual(result.returncode, 0, result.stderr)
        collections = list((project/'local_logs').glob('airplay-live.*'))
        self.assertEqual(len(collections), 1)
        self.assertEqual((collections[0]/'video-startup-state.log').read_text(), 'STARTUP-SNAPSHOT\n')
        self.assertEqual((collections[0]/'video-startup-events.log').read_text(),
                         'servicemgr procstart carplay_video_service failed\n')
        self.assertIn('unrelated system event', (collections[0]/'system-state.log').read_text())


if __name__ == '__main__':
    unittest.main()
