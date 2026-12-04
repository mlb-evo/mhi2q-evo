"""Exercise real Linux PTYs; fake dmdt intentionally loses output on pipes."""
import os
from pathlib import Path
import signal
import subprocess
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]


def run_tests():
    with tempfile.TemporaryDirectory(prefix="dmdt-pty-test-") as directory:
        temp = Path(directory)
        fake, helper = temp / "fake_dmdt", temp / "dmdt_capture"
        compiler_env = dict(os.environ, PATH="/usr/bin:/bin")
        subprocess.run(["gcc", "-std=gnu99", "-Wall", "-Wextra", "-Werror",
                        str(ROOT / "tests/dmdt_capture_fake.c"), "-o", str(fake)],
                       env=compiler_env, check=True)
        subprocess.run(["gcc", "-std=gnu99", "-Wall", "-Wextra", "-Werror",
                        '-DDMDT_PATH="' + str(fake) + '"', "-DCAPTURE_TIMEOUT_SECONDS=1",
                        str(ROOT / "src/dmdt_capture/dmdt_capture.c"), "-o", str(helper)],
                       env=compiler_env, check=True)
        lost = subprocess.run([str(fake), "gd"], capture_output=True, text=True)
        assert lost.returncode == 0 and lost.stdout == ""
        print("PASS reproduction: direct pipe loses dmdt output")
        for command, expected in (("gd", "displaymanager knows 2"), ("gs", "context id: 74")):
            proc = subprocess.run([str(helper), command], capture_output=True, text=True, timeout=3)
            assert proc.returncode == 0 and expected in proc.stdout, proc
        print("PASS PTY: gd/gs output survives capture")
        # Pass actual PTY bytes (including CRLF) through the real inventory parser.
        runner = temp / "run_airplay_video.sh"
        runner.write_text((ROOT / "scripts/run_airplay_video.sh").read_text().replace("/tmp/carplay_video_probe.log", str(temp / "video.log")))
        probe = temp / "carplay_video_decoder"
        probe.write_text('#!/bin/sh\necho "PROBE_STARTED_AFTER_VALID_INVENTORY"\n')
        probe.chmod(0o755)
        sleep = temp / "sleep"
        sleep.write_text('#!/bin/sh\nexit 0\n')
        sleep.chmod(0o755)
        env = dict(os.environ, PATH=str(temp) + ":" + os.environ["PATH"])
        env.pop("DMDT", None)
        proc = subprocess.run(["sh", str(runner), "show"], env=env,
                              capture_output=True, text=True, timeout=5)
        assert proc.returncode == 0 and "PROBE_STARTED_AFTER_VALID_INVENTORY" in (temp / "video.log").read_text(), proc
        print("PASS integration: wrapper parses actual PTY inventory before starting probe")
        for mode, code, expected in (("empty", 1, "no output"), ("failure", 7, "fake IPC failure"),
                                     ("hang", 124, "timeout")):
            pid_file = temp / "child.pid"
            env = dict(os.environ, CAPTURE_CASE=mode, CAPTURE_PID_FILE=str(pid_file))
            proc = subprocess.run([str(helper), "gd"], env=env, capture_output=True, text=True, timeout=3)
            assert proc.returncode == code and expected in proc.stdout + proc.stderr, proc
            pid = int(pid_file.read_text())
            try:
                os.kill(pid, 0)
            except ProcessLookupError:
                pass
            else:
                raise AssertionError("debug child remains alive: " + str(pid))
            print("PASS PTY cleanup:", mode)
        proc = subprocess.run([str(helper), "gd"], env=dict(os.environ, CAPTURE_CASE="large"),
                              capture_output=True, text=True, timeout=3)
        assert proc.returncode == 0 and len(proc.stdout.splitlines()) == 4000, proc
        assert proc.stdout.splitlines()[-1] == "displayable row 3999"
        print("PASS PTY: all buffered rows drained after child exit")
        for args in ([], ["sc"], ["dc"], ["gd", "extra"]):
            proc = subprocess.run([str(helper)] + args, capture_output=True, text=True)
            assert proc.returncode == 2 and "read only" in proc.stderr
        print("PASS PTY: mutation commands and extra arguments rejected")

        pid_file.unlink()
        env = dict(os.environ, CAPTURE_CASE="hang", CAPTURE_PID_FILE=str(pid_file))
        proc = subprocess.Popen([str(helper), "gd"], env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        deadline = time.monotonic() + 0.8
        while not pid_file.exists() and time.monotonic() < deadline:
            time.sleep(0.01)
        assert pid_file.exists()
        proc.send_signal(signal.SIGTERM)
        _, stderr = proc.communicate(timeout=2)
        assert proc.returncode == 143 and b"interrupted" in stderr
        try:
            os.kill(int(pid_file.read_text()), 0)
        except ProcessLookupError:
            pass
        else:
            raise AssertionError("interrupted capture left a live child")
        print("PASS PTY: SIGTERM reaps debug client")


if __name__ == "__main__":
    run_tests()
