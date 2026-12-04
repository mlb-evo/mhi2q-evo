#!/usr/bin/env python3
"""Collect candidate DIO configuration and raw serial sources through one SSH connection."""
import argparse
import hashlib
import re
from pathlib import Path
import shlex
import subprocess
import tempfile
import uuid

ROOT = Path(__file__).resolve().parents[1]


def command(path):
    if not re.fullmatch(r'/[A-Za-z0-9_./-]+', path):
        raise ValueError('Invalid helper path')
    q = shlex.quote(path)
    prefix = (
        'set -eu; umask 077; '
        'PATH=/mnt/app/armle/usr/bin:/usr/bin:/bin:$PATH; export PATH; '
        '(set -C; : > ' + q + ') || exit 20; '
        "trap 'rm -f " + q + "' EXIT; "
        "trap 'exit 21' HUP INT TERM; "
        'cat > ' + q + '; chmod 700 ' + q + '; ')
    return prefix + q


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--target', default='mmi')
    parser.add_argument('--show-command', action='store_true', help='no connection')
    args = parser.parse_args()
    if (not args.target or args.target.startswith('-') or
            any(c.isspace() for c in args.target)):
        parser.error('Invalid SSH target')
    remote_path = '/tmp/identity-source-' + uuid.uuid4().hex
    remote = command(remote_path)
    argv = ['ssh', '-T', '-o', 'BatchMode=yes', '-o', 'ConnectTimeout=8',
            '-o', 'ServerAliveInterval=3', '-o', 'ServerAliveCountMax=2',
            '-o', 'ControlMaster=no', '-o', 'ControlPath=none', args.target, remote]
    print('Читаются конфиги DIO и raw serial; настройки не меняются, телефон не требуется.', flush=True)
    print('Запуск: ' + shlex.join(argv), flush=True)
    if args.show_command:
        return
    binary = ROOT / 'build/identity-source-capture/identity_source_capture'
    if not binary.is_file():
        parser.error('Сначала выполните sh scripts/build_identity_source_capture.sh на Mac')
    data = binary.read_bytes()
    if len(data) > 256 * 1024 or data[:6] != b'\x7fELF\x01\x01':
        parser.error('Unexpected identity capture artifact')
    digest_file = binary.with_suffix('.sha256')
    if (not digest_file.is_file() or
            digest_file.read_text().strip() != hashlib.sha256(data).hexdigest()):
        parser.error('Helper checksum mismatch; rebuild on Mac')
    output_root = ROOT / 'local_logs'
    output_root.mkdir(exist_ok=True)
    folder = Path(tempfile.mkdtemp(prefix='identity-source.', dir=output_root))
    (folder / 'probe.sha256').write_text(hashlib.sha256(data).hexdigest() + '\n')
    print('Сбор: ' + str(folder), flush=True)
    try:
        result = subprocess.run(argv, input=data, capture_output=True,
                                timeout=45)
        stdout, stderr, code = result.stdout, result.stderr, result.returncode
    except subprocess.TimeoutExpired as exc:
        stdout, stderr, code = exc.stdout or b'', exc.stderr or b'', 124
    # mkdtemp is 0700; raw SSH output stays inside that private directory.
    (folder / 'files-stream.bin').write_bytes(stdout)
    (folder / 'ssh.stderr').write_bytes(stderr)
    try:
        from .identity_source_files import save_identity
    except ImportError:
        from identity_source_files import save_identity
    okay, summary = save_identity(stdout, folder, code)
    (folder / 'SUMMARY.txt').write_text(summary)
    print(summary.strip())
    print('Логи сохранены: ' + str(folder))
    if not okay:
        print('При обрыве helper ограничен %d секундами; временный файл: %s' %
              (20, remote_path))
        raise SystemExit(1)


if __name__ == '__main__':
    main()
