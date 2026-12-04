#!/usr/bin/env python3
"""Read selected SDIS tablet files over USB ADB; never contact the head unit."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import secrets
import shlex
import shutil
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[1]
FILES = (
    "/mnt/factory/device-cert_client.pem",
    "/etc/eso/certs/mib.pem",
    "/system/etc/eso/certs/mib.pem",
    "/system/etc/eso/framework.json",
    "/system/etc/eso/gatewayconfiguration.json",
    "/system/build.prop",
)
PERSONALIZATION_FILES = (
    "/mnt/factory/ika_key",
    "/mnt/factory/gfa_key",
    "/mnt/eso/prot/config.prop",
    "/mnt/eso/sdc/uart.status.pairing.ika.bin",
    "/mnt/eso/sdc/uart.status.pairing.gfa.bin",
    "/mnt/eso/sdc/uart.status.pairing.vin.bin",
)
QUERIES = {
    "identity": "id",
    "mounts": "cat /proc/mounts",
    "processes": "ps",
    "services": "service list",
    "packages": "pm list packages -f",
    "selinux": "cat /sys/fs/selinux/enforce",
    "factory-list": "ls -la /mnt/factory",
    "protection-list": "ls -la /mnt/eso/prot /mnt/eso/sdc",
    "crypto-list": "ls -l /system/lib/lib*tz* /system/lib/lib*tf* "
                   "/system/lib/lib*prot* /system/lib/lib*sdc* /dev/tf* /dev/tee*",
}
TIMEOUT_SECONDS = 30


def run(argv, timeout=TIMEOUT_SECONDS):
    return subprocess.run(argv, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                          stdin=subprocess.DEVNULL, timeout=timeout, check=False)


def private_write(path, data):
    path.parent.mkdir(parents=True, exist_ok=True, mode=0o700)
    with path.open("xb") as stream:
        os.chmod(path, 0o600)
        stream.write(data)


def read_command(adb, serial, command, use_su=False, runner=run):
    # Legacy Android ADB does not reliably return the remote shell exit code.
    # Frame stdout and append our own status; exec-out avoids PTY CR/LF changes.
    marker = "SDIS_" + secrets.token_hex(16)
    remote = ("echo " + marker + "; ( " + command + " ) 2>/dev/null; "
              "sdis_read_status=$?; echo; echo " + marker +
              "_RC=$sdis_read_status")
    shell = "su -c " if use_su else "sh -c "
    argv = [adb, "-s", serial, "exec-out", shell + shlex.quote(remote)]
    try:
        result = runner(argv)
    except subprocess.TimeoutExpired:
        return {"status": "timeout"}, b"", b""
    prefix = (marker + "\n").encode()
    suffix = ("\n" + marker + "_RC=").encode()
    body, found, status = result.stdout.rpartition(suffix)
    if (result.returncode != 0 or not body.startswith(prefix) or not found
            or not status.rstrip(b"\n").isdigit()):
        return {"status": "transport-or-framing-error",
                "host_returncode": result.returncode}, result.stdout, result.stderr
    remote_rc = int(status.strip())
    return {"status": "ok" if remote_rc == 0 else "remote-error",
            "remote_returncode": remote_rc}, body[len(prefix):], result.stderr


def find_adb(explicit):
    if explicit:
        return explicit
    return shutil.which("adb") or "/opt/homebrew/bin/adb"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--adb", help="path to host adb executable")
    parser.add_argument("--serial", required=True, help="USB SDIS serial from adb devices -l")
    parser.add_argument("--su", action="store_true", help="use existing su -c; does not root/restart adbd")
    parser.add_argument("--include-personalization", action="store_true",
                        help="also copy IKA/GFA and pairing files into private local storage")
    parser.add_argument("--plan", action="store_true", help="print read plan without invoking adb")
    args = parser.parse_args()
    files = FILES + PERSONALIZATION_FILES if args.include_personalization else FILES
    if args.plan:
        print(json.dumps({"files": files, "queries": QUERIES,
                          "access": "su" if args.su else "shell"}, indent=2))
        return 0
    adb = find_adb(args.adb)
    # Ignore environment settings which could redirect ADB to a remote server.
    for name in ("ADB_SERVER_SOCKET", "ANDROID_ADB_SERVER_ADDRESS",
                 "ANDROID_ADB_SERVER_PORT", "ANDROID_SERIAL"):
        os.environ.pop(name, None)
    try:
        transport = run([adb, "-s", args.serial, "get-devpath"])
        if transport.returncode or not transport.stdout.strip().startswith(b"usb:"):
            raise ValueError("Selected serial must be a connected USB device")
        check, product, _ = read_command(adb, args.serial, "getprop ro.product.device")
        if check["status"] != "ok" or product.strip() != b"sdis1":
            raise ValueError("Selected device is not the expected SDIS sdis1 tablet")
        check, identity, _ = read_command(adb, args.serial, "id", args.su)
        if check["status"] != "ok" or (args.su and b"uid=0(" not in identity):
            raise ValueError("Requested shell access unavailable (su requires existing root)")
    except (OSError, subprocess.TimeoutExpired, ValueError) as error:
        print("Preflight failed: " + str(error))
        return 2
    parent = ROOT / "local_logs"
    parent.mkdir(exist_ok=True)
    old_umask = os.umask(0o077)
    try:
        output = Path(tempfile.mkdtemp(prefix="sdis-tablet-", dir=parent))
        manifest = {"device": "sdis1", "access": "su" if args.su else "shell",
                    "transport": "USB", "files": {}, "queries": {}}
        for name, command in QUERIES.items():
            status, data, stderr = read_command(adb, args.serial, command, args.su)
            private_write(output / "queries" / (name + ".txt"), data)
            if stderr:
                private_write(output / "errors" / (name + ".txt"), stderr)
            manifest["queries"][name] = status
        for remote_path in files:
            quoted = shlex.quote(remote_path)
            command = "if [ -f " + quoted + " ] && [ -r " + quoted + \
                      " ]; then cat " + quoted + "; else exit 4; fi"
            status, data, stderr = read_command(adb, args.serial, command, args.su)
            if status["status"] == "ok":
                local = output / "files" / remote_path.lstrip("/")
                private_write(local, data)
                status.update(bytes=len(data), sha256=hashlib.sha256(data).hexdigest())
            elif data:
                private_write(output / "errors" / (remote_path.lstrip("/") + ".stdout"), data)
            if stderr:
                private_write(output / "errors" / (remote_path.lstrip("/") + ".stderr"), stderr)
            manifest["files"][remote_path] = status
        private_write(output / "manifest.json", (json.dumps(manifest, indent=2) + "\n").encode())
    finally:
        os.umask(old_umask)
    print("Private capture: " + str(output))
    for path, status in manifest["files"].items():
        print(status["status"] + " " + path)
    print("Key contents and raw diagnostic output are saved locally, not printed.")
    return 0 if all(item["status"] == "ok" for item in manifest["files"].values()) else 1


if __name__ == "__main__":
    raise SystemExit(main())
