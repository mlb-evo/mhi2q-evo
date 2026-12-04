"""Detached startup, bounded retries and exact-child shutdown on the host."""
import os
from pathlib import Path
import subprocess
import tempfile
import time
import unittest

ROOT = Path(__file__).resolve().parents[1]


class SupervisorTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.folder = Path(self.temp.name)
        self.hooks = self.folder/'hooks'
        self.hooks.mkdir()
        self.stop = self.folder/'stop'
        self.lock = self.folder/'lock'
        self.observed = self.folder/'observed'
        self.log = self.folder/'supervisor.log'
        self.supervisor = self.folder/'supervisor.sh'
        text = (ROOT/'deploy/servicemgr/carplay_video_supervisor.sh').read_text()
        text = text.replace('H=/mnt/app/root/hooks', 'H='+str(self.hooks))
        text = text.replace('/tmp/carplay_supervisor.stop', str(self.stop))
        text = text.replace('/tmp/carplay_video_supervisor.lock', str(self.lock))
        text = text.replace('/tmp/carplay_video_start.log', str(self.folder/'start.log'))
        text = text.replace('/tmp/carplay_video_service.log', str(self.folder/'service.log'))
        text = text.replace('RESTART_DELAY_SECONDS=5', 'RESTART_DELAY_SECONDS=0')
        # Apply the already established HU shell constraint to the host builtin.
        self.supervisor.write_text('printf() { return 99; }\n'+text)
        for name in ('carplay_video_service','carplay_video_decoder','dmdt_capture'):
            path=self.hooks/name
            path.write_text('#!/bin/sh\nexit 0\n')
            path.chmod(0o755)
        self.wrapper('echo start >> "'+str(self.observed)+'"\nexit 7\n')
        self.children=[]
        self.addCleanup(self.cleanup)

    def cleanup(self):
        for child in self.children:
            if child.poll() is None:
                child.terminate()
                child.wait(timeout=3)
        self.hooks.chmod(0o755)

    def wrapper(self, body):
        path=self.hooks/'carplay_video_service'
        path.write_text('#!/bin/sh\n'+body)
        path.chmod(0o755)

    def enable(self):
        (self.hooks/'carplay_video_auto.enabled').touch()

    def run_supervisor(self):
        return subprocess.run(['sh',str(self.supervisor)],text=True,capture_output=True,timeout=3)

    def wait_file(self, path):
        deadline=time.monotonic()+3
        while not path.exists() and time.monotonic()<deadline:
            time.sleep(.01)
        self.assertTrue(path.exists())

    def running_child(self):
        self.enable()
        self.wrapper('echo $$ > "'+str(self.observed)+'"\nexec sleep 30\n')
        child=subprocess.Popen(['sh',str(self.supervisor)],stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
        self.children.append(child)
        self.wait_file(self.observed)
        return child

    def test_gates_and_missing_dependency_do_not_launch(self):
        self.assertEqual(self.run_supervisor().returncode,0)
        self.enable()
        self.stop.touch()
        self.assertEqual(self.run_supervisor().returncode,0)
        self.stop.unlink()
        (self.hooks/'dmdt_capture').unlink()
        self.assertNotEqual(self.run_supervisor().returncode,0)
        self.assertFalse(self.observed.exists())
        self.assertFalse(self.lock.exists())

    def test_three_restarts_then_stop_with_read_only_hooks(self):
        self.enable()
        self.hooks.chmod(0o555)
        result=self.run_supervisor()
        self.assertEqual(result.returncode,0,result.stderr)
        self.assertEqual(len(self.observed.read_text().splitlines()),4)
        self.assertIn('restart limit reached',result.stdout)
        self.assertFalse(self.lock.exists())

    def test_lock_blocks_duplicate_and_term_reaps_owned_child(self):
        child=self.running_child()
        owned_pid=int(self.observed.read_text())
        duplicate=self.run_supervisor()
        self.assertNotEqual(duplicate.returncode,0)
        self.assertIn('lock exists',duplicate.stdout)
        child.terminate()
        child.wait(timeout=3)
        self.assertFalse(self.lock.exists())
        with self.assertRaises(ProcessLookupError): os.kill(owned_pid,0)

    def test_stop_after_service_exit_does_not_restart(self):
        self.enable()
        self.wrapper('echo start >> "'+str(self.observed)+'"\n'
                     ': > "'+str(self.stop)+'"\nexit 0\n')
        result=self.run_supervisor()
        self.assertEqual(result.returncode,0)
        self.assertEqual(self.observed.read_text().splitlines(),['start'])

    def test_background_command_returns_before_child_exits(self):
        self.enable()
        self.wrapper('echo $$ > "'+str(self.observed)+'"\nexec sleep 30\n')
        command='sh '+str(self.supervisor)+' </dev/null >>'+str(self.log)+' 2>&1 &'
        subprocess.run(['sh','-c',command],check=True,timeout=2)
        self.wait_file(self.observed)
        supervisor_pid=int(self.lock.read_text())
        owned_pid=int(self.observed.read_text())
        try:
            os.kill(supervisor_pid,15)
            deadline=time.monotonic()+3
            while self.lock.exists() and time.monotonic()<deadline: time.sleep(.01)
            self.assertFalse(self.lock.exists())
            with self.assertRaises(ProcessLookupError): os.kill(owned_pid,0)
        finally:
            try: os.kill(supervisor_pid,15)
            except ProcessLookupError: pass

    def test_service_environment_and_direct_child_pid(self):
        self.enable()
        self.wrapper('echo "$$:$GRAPHICS_ROOT:$IPL_CONFIG_DIR:${LD_PRELOAD-unset}:$1" > "'+str(self.observed)+'"\nexec sleep 30\n')
        child = subprocess.Popen(['sh', str(self.supervisor)], stdout=subprocess.DEVNULL,
                                 stderr=subprocess.DEVNULL, env={**os.environ, 'LD_PRELOAD': 'unused'})
        self.children.append(child)
        self.wait_file(self.observed)
        pid, environment = self.observed.read_text().strip().split(':', 1)
        self.assertEqual(environment, '/proc/boot:/etc/eso/production:unset:'+str(self.hooks))
        child.terminate()
        child.wait(timeout=3)
        self.assertFalse(self.lock.exists())
        with self.assertRaises(ProcessLookupError): os.kill(int(pid), 0)

    def test_existing_lock_is_not_deleted(self):
        self.enable()
        self.lock.write_text('123\n')
        result=self.run_supervisor()
        self.assertNotEqual(result.returncode,0)
        self.assertEqual(self.lock.read_text(),'123\n')


if __name__=='__main__': unittest.main()
