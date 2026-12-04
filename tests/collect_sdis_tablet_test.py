#!/usr/bin/env python3
"""Host tests for legacy ADB binary framing and private SDIS capture."""

import importlib.util
import json
from pathlib import Path
import re
import shutil
import stat
import subprocess
import sys
import unittest
from unittest.mock import patch


ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("collector", ROOT / "scripts/collect_sdis_tablet.py")
collector = importlib.util.module_from_spec(spec)
spec.loader.exec_module(collector)
PAYLOAD = b"private-test-only\x00\xff\r\nSDIS_READ_RC=0\n"


def fake_adb(argv, timeout=30):
    if argv[-1] == "get-devpath":
        return subprocess.CompletedProcess(argv, 0, b"usb:1-2\n", b"")
    assert argv[3] == "exec-out", argv
    command = argv[4]
    marker = re.search(r"SDIS_[0-9a-f]{32}", command).group(0)
    if "getprop ro.product.device" in command:
        data = b"sdis1\n"
    elif "id )" in command:
        data = b"uid=0(root) gid=0(root)\n"
    else:
        data = PAYLOAD
    return subprocess.CompletedProcess(argv, 0,
        marker.encode() + b"\n" + data + b"\n" + marker.encode() + b"_RC=0\n", b"")


class CaptureTest(unittest.TestCase):
    def test_binary_legacy_status(self):
        status, data, _ = collector.read_command("adb", "usb-serial", "cat /file", runner=fake_adb)
        self.assertEqual(status["status"], "ok")
        self.assertEqual(data, PAYLOAD)

    def test_remote_error_is_not_a_file(self):
        def denied(argv):
            result = fake_adb(argv)
            result.stdout = result.stdout.replace(b"_RC=0\n", b"_RC=4\n")
            return result
        status, _, _ = collector.read_command("adb", "serial", "cat /file", runner=denied)
        self.assertEqual(status["status"], "remote-error")

    def test_unframed_or_timeout_rejected(self):
        status, _, _ = collector.read_command("adb", "serial", "id",
            runner=lambda argv: subprocess.CompletedProcess(argv, 0, b"su denied\n", b""))
        self.assertEqual(status["status"], "transport-or-framing-error")
        def expired(argv):
            raise subprocess.TimeoutExpired(argv, 30)
        status, _, _ = collector.read_command("adb", "serial", "id", runner=expired)
        self.assertEqual(status["status"], "timeout")

    def test_capture_permissions_and_no_secret_output(self):
        import io
        output = io.StringIO()
        # Explicit runner default is replaced separately for main's reads.
        original = collector.read_command
        def read(*args, **kwargs):
            return original(*args, **kwargs, runner=fake_adb)
        before = set((ROOT / "local_logs").glob("sdis-tablet-*"))
        try:
            with patch.object(sys, "argv", ["collect", "--serial", "tablet", "--su"]), \
                    patch.object(collector, "run", fake_adb), \
                    patch.object(collector, "read_command", read), patch("sys.stdout", output):
                self.assertEqual(collector.main(), 0)
            new = set((ROOT / "local_logs").glob("sdis-tablet-*")) - before
            self.assertEqual(len(new), 1)
            capture = new.pop()
            self.assertNotIn("private-test-only", output.getvalue())
            self.assertEqual(stat.S_IMODE(capture.stat().st_mode), 0o700)
            for path in capture.rglob("*"):
                if path.is_file():
                    self.assertEqual(stat.S_IMODE(path.stat().st_mode), 0o600)
            manifest = json.loads((capture / "manifest.json").read_text())
            for remote in collector.FILES:
                self.assertEqual((capture / "files" / remote.lstrip("/")).read_bytes(), PAYLOAD)
                self.assertEqual(manifest["files"][remote]["status"], "ok")
        finally:
            for path in set((ROOT / "local_logs").glob("sdis-tablet-*")) - before:
                shutil.rmtree(path)

    def test_reject_network_and_wrong_device(self):
        def network(argv, timeout=30):
            return subprocess.CompletedProcess(argv, 0, b"192.0.2.1:5555\n", b"")
        with patch.object(sys, "argv", ["collect", "--serial", "network"]), \
                patch.object(collector, "run", network), patch("builtins.print"):
            self.assertEqual(collector.main(), 2)
        with patch.object(sys, "argv", ["collect", "--serial", "other"]), \
                patch.object(collector, "run", fake_adb), \
                patch.object(collector, "read_command", return_value=({"status": "ok"}, b"other\n", b"")), \
                patch("builtins.print"):
            self.assertEqual(collector.main(), 2)


if __name__ == "__main__":
    unittest.main()
