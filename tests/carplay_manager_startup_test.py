"""Exercise the application entry point, closed stderr and native signal reset."""
import os
from pathlib import Path
import signal
import subprocess
import sys
import tempfile
import time


def run(executable):
    with tempfile.TemporaryDirectory() as temporary:
        directory = Path(temporary)
        for closed in ((2,), (0, 1, 2)):
            log = directory / ('manager-' + str(len(closed)) + '.log')
            env = dict(os.environ, CM_STARTUP_TEST_LOG=str(log))

            def close_stdio():
                for fd in closed:
                    os.close(fd)

            child = subprocess.Popen([str(executable)], env=env, preexec_fn=close_stdio)
            try:
                deadline = time.monotonic() + 5
                while not log.exists() or 'carplay_manager=unified_runtime transport=usb' not in log.read_text():
                    assert child.poll() is None, 'application exited before supervisor readiness'
                    assert time.monotonic() < deadline, 'startup deadline expired'
                    time.sleep(0.01)
                child.send_signal(signal.SIGTERM)
                assert child.wait(timeout=5) == 1, 'unified runtime did not report interrupted ownership'
            finally:
                if child.poll() is None:
                    child.kill()
                    child.wait()
            text = log.read_text()
            assert 'carplay_manager=process_start' in text
            assert 'fixture=native_shutdown' in text
            assert 'async-log shutdown' in text
            assert log.stat().st_mode & 0o777 == 0o600

        # A log over the limit is truncated in place at start (no rename in /tmp).
        oversized = directory / 'oversized.log'
        with oversized.open('wb') as stream:
            stream.write(b'old session\n' * (4 * 1024 * 1024 // 12 + 1))
        oversized.chmod(0o600)
        inode = oversized.stat().st_ino
        child = subprocess.Popen([str(executable)], env=dict(env, CM_STARTUP_TEST_LOG=str(oversized),
                                                             CM_STARTUP_TEST_FAIL='1'))
        assert child.wait(timeout=5) == 1
        text = oversized.read_text()
        assert 'old session' not in text and 'carplay_manager=log_truncated previous_bytes=' in text
        assert 'carplay_manager=process_start' in text
        assert oversized.stat().st_ino == inode

        # Init failure still drains diagnostics and runs the native cleanup path.
        env['CM_STARTUP_TEST_FAIL'] = '1'
        previous = len(log.read_text())
        assert subprocess.run([str(executable)], env=env).returncode == 1
        failed = log.read_text()[previous:]
        assert 'carplay_manager=runtime_end status=1' in failed
        assert 'fixture=native_shutdown' in failed

        if os.environ.get('CM_STARTUP_TEST_QNX_METADATA'):
            mismatch = directory / 'inode-mismatch.log'
            mismatch.write_text('original\n')
            mismatch.chmod(0o600)
            mismatch_env = dict(env, CM_STARTUP_TEST_LOG=str(mismatch))
            child = subprocess.Popen([str(executable)], env=mismatch_env)
            assert child.wait(timeout=5) == 1
            text = Path(str(mismatch) + '.' + str(child.pid)).read_text()
            assert 'primary_log_failed operation=opened_identity errno=0' in text
            assert 'primary_log_metadata stage=before' in text
            assert 'primary_log_metadata stage=opened' in text
            assert 'carplay_manager=process_start' in text
            assert mismatch.read_text() == 'original\n'

        # Never follow a symlink or change its unrelated target.
        log.unlink()
        victim = directory / 'unrelated'
        victim.write_text('untouched\n')
        log.symlink_to(victim)
        child = subprocess.Popen([str(executable)], env=env)
        assert child.wait(timeout=5) == 1
        fallback = Path(str(log) + '.' + str(child.pid))
        text = fallback.read_text()
        assert 'primary_log_failed operation=before_metadata errno=0' in text
        assert 'primary_log_metadata stage=before' in text
        assert 'carplay_manager=process_start' in text
        assert 'async-log shutdown' in text
        assert fallback.stat().st_mode & 0o777 == 0o600
        assert victim.read_text() == 'untouched\n'
        # An unsafe shared path does not prevent a healthy second session.
        healthy = dict(env)
        healthy.pop('CM_STARTUP_TEST_FAIL')
        child = subprocess.Popen([str(executable)], env=healthy)
        fallback = Path(str(log) + '.' + str(child.pid))
        try:
            deadline = time.monotonic() + 5
            while not fallback.exists() or 'carplay_manager=unified_runtime transport=usb' not in fallback.read_text():
                assert child.poll() is None, 'fallback logger prevented startup'
                assert time.monotonic() < deadline
                time.sleep(0.01)
            child.send_signal(signal.SIGTERM)
            assert child.wait(timeout=5) == 1
        finally:
            if child.poll() is None:
                child.kill()
                child.wait()
        assert victim.read_text() == 'untouched\n'

        # Exclusive fallback refuses an existing PID path too.
        def occupy_fallback():
            Path(str(log) + '.' + str(os.getpid())).write_text('reserved\n')

        child = subprocess.Popen([str(executable)], env=env, preexec_fn=occupy_fallback)
        assert child.wait(timeout=5) == 70
        assert Path(str(log) + '.' + str(child.pid)).read_text() == 'reserved\n'
        # Ordinary host builds continue to reject genuinely multiply linked logs.
        if not os.environ.get('CM_STARTUP_TEST_QNX_METADATA'):
            log.unlink()
            victim.chmod(0o600)
            os.link(victim, log)
            assert subprocess.run([str(executable)], env=env).returncode == 1
            assert victim.read_text() == 'untouched\n'
    print('Application startup: closed stderr, native signal reset, cleanup, safe fallback and log symlink refusal passed')


if __name__ == '__main__':
    run(Path(sys.argv[1]).resolve())
