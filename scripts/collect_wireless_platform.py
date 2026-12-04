#!/usr/bin/env python3
"""Run the bounded platform self-test using one SSH connection, no install/reboot."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shlex
import subprocess
import tempfile
import uuid

ROOT = Path(__file__).resolve().parents[1]


def remote_command(token):
    if not re.fullmatch(r"[0-9a-f]{32}", token):
        raise ValueError("Invalid temporary token")
    path = "/tmp/wireless-platform-" + token
    return (
        "set -eu; umask 077; test \"$(uname -s)\" = QNX; "
        f"if [ -e {path} ] || [ -L {path} ]; then echo 'Temporary path exists' >&2; exit 20; fi; "
        f"(set -C; : > {path}) || {{ echo 'Cannot create temporary file' >&2; exit 21; }}; "
        f"trap 'rm -f {path}' EXIT; trap 'exit 21' HUP INT TERM; "
        f"cat > {path}; chmod 700 {path}; {path}"
    )


def artifact():
    folder = ROOT / "build/wireless-platform"
    data = (folder / "wireless_platform_probe").read_bytes()
    expected = json.loads((folder / "manifest.json").read_text())["wireless_platform_probe"]
    if hashlib.sha256(data).hexdigest() != expected:
        raise ValueError("Binary does not match build manifest; rebuild")
    if data[:7] != b"\x7fELF\x01\x01\x01" or int.from_bytes(data[18:20], "little") != 40:
        raise ValueError("Expected little-endian ARM ELF")
    return data, expected


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--target", default="mmi")
    args = parser.parse_args()
    if not re.fullmatch(r"[A-Za-z0-9_][A-Za-z0-9_.@-]*", args.target):
        parser.error("Invalid SSH target")
    try:
        data, digest = artifact()
    except (OSError, ValueError, KeyError) as exc:
        parser.exit(1, f"STOP: {exc}\nСначала: sh scripts/build_wireless_platform_probe.sh\n")
    logs = ROOT / "local_logs"
    logs.mkdir(exist_ok=True)
    session = Path(tempfile.mkdtemp(prefix="wireless-platform.", dir=logs))
    session.chmod(0o700)
    cmd = ["ssh", "-T", "-o", "BatchMode=yes", "-o", "ConnectTimeout=8",
           "-o", "ServerAliveInterval=5", "-o", "ServerAliveCountMax=3",
           "-o", "ControlMaster=no", "-o", "ControlPath=none",
           args.target, remote_command(uuid.uuid4().hex)]
    print("MMI включена, SSH доступен. Действий с телефоном не требуется.", flush=True)
    print("Тест до 90 секунд: криптография, RNG, TCP только 127.0.0.1. "
          "Установки hook и перезагрузки нет.", flush=True)
    print("Сбор: " + str(session), flush=True)
    print("Запуск: " + shlex.join(cmd), flush=True)
    rc = 1
    try:
        result = subprocess.run(cmd, input=data, capture_output=True, timeout=115)
        stdout, stderr, rc = result.stdout, result.stderr, result.returncode
    except subprocess.TimeoutExpired as exc:
        stdout, stderr = exc.stdout or b"", exc.stderr or b""
        stderr += b"\nHost SSH deadline expired; native deadline is 90 seconds.\n"
        rc = 124
    except OSError as exc:
        stdout, stderr = b"", str(exc).encode()
    for name, content in (("stdout.txt", stdout), ("stderr.txt", stderr)):
        path = session / name
        path.write_bytes(content)
        path.chmod(0o600)
    lines = stdout.decode("utf-8", "replace").splitlines()
    complete = rc == 0 and "COMPLETE" in lines and all(
        any(line.startswith(prefix) for line in lines)
        for prefix in ("crypto_pair_verify_and_type130=PASS", "rng_read_and_x25519=PASS",
                       "loopback_aead_type130=PASS"))
    summary = ("COMPLETE" if complete else "INCOMPLETE") + f"\nSSH exit={rc}\n"
    summary += "Only synthetic identities and loopback tested; no iPhone interoperability claim.\n"
    (session / "SUMMARY.txt").write_text(summary)
    (session / "manifest.json").write_text(json.dumps({"sha256": digest, "ssh_exit": rc}, indent=2) + "\n")
    print(stdout.decode("utf-8", "replace"), end="")
    if not complete:
        print(stderr.decode("utf-8", "replace"), end="")
    print("Логи сохранены: " + str(session))
    print("Restore не нужен: временный файл удаляется после завершения; прошивка не менялась.")
    return 0 if complete else 1


if __name__ == "__main__":
    os.umask(0o077)
    raise SystemExit(main())
