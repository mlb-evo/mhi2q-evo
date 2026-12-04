#!/usr/bin/env python3
"""User-run, read-only collection of the HU directory containing COMM libraries.

One SSH discovery and one recursive SCP download; no upload or remote writes.
Run this yourself from the workstation. The coding agent must never run it
against the head unit.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
CANDIDATES = ('/lib', '/usr/lib', '/eso/lib', '/proc/boot')
REQUIRED = ('libcomm.so', 'libiplcommon.so')
OPTIONS = ['-o', 'BatchMode=yes', '-o', 'ConnectTimeout=8',
           '-o', 'ConnectionAttempts=1', '-o', 'ServerAliveInterval=5',
           '-o', 'ServerAliveCountMax=3', '-o', 'ControlMaster=no',
           '-o', 'ControlPath=none']
MARKER = 'COMM_LIBRARY_DIRECTORY='


def discovery_command():
    # Fixed paths only. No utilities missing on P5092, staging or mutable files.
    return (
        'for base in ' + ' '.join(CANDIDATES) + '; do '
        'if [ -f "$base/libcomm.so" ] && [ -f "$base/libiplcommon.so" ]; then '
        'echo "' + MARKER + '$base"; exit 0; fi; done; '
        'echo "COMM libraries not found together in known directories" >&2; exit 2'
    )


def scp_command(target, remote_dir, local_dir):
    if remote_dir not in CANDIDATES:
        raise ValueError('Unexpected remote directory')
    return ['scp', '-O', '-r', *OPTIONS, target + ':' + remote_dir, str(local_dir)]


def inventory(folder):
    result = []
    for path in sorted(folder.rglob('*')):
        if path.is_symlink() or not path.is_file():
            continue
        digest = hashlib.sha256()
        with path.open('rb') as stream:
            while True:
                block = stream.read(1024 * 1024)
                if not block:
                    break
                digest.update(block)
        result.append({'path': path.relative_to(folder).as_posix(),
                       'size': path.stat().st_size, 'sha256': digest.hexdigest()})
    return result


def validate_libraries(folder):
    errors = []
    for name in REQUIRED:
        path = folder / name
        if path.is_symlink() or not path.is_file():
            errors.append(name + ': missing regular file')
            continue
        with path.open('rb') as stream:
            header = stream.read(52)
        if (len(header) != 52 or header[:7] != b'\x7fELF\x01\x01\x01' or
                int.from_bytes(header[18:20], 'little') != 40):
            errors.append(name + ': expected ELF32 little-endian ARM')
    return errors


def collect(target, session):
    ssh = ['ssh', '-T', *OPTIONS, target, discovery_command()]
    report = {'target': target, 'complete': False, 'ssh_command': ssh,
              'scp_command': None, 'remote_directory': None,
              'files': [], 'errors': []}
    try:
        print('Поиск каталога libcomm.so и libiplcommon.so…', flush=True)
        found = subprocess.run(ssh, capture_output=True, timeout=30)
        (session / 'discovery.stdout').write_bytes(found.stdout)
        (session / 'discovery.stderr').write_bytes(found.stderr)
        report['ssh_exit'] = found.returncode
        directories = [line[len(MARKER):] for line in
                       found.stdout.decode('utf-8', 'replace').splitlines()
                       if line.startswith(MARKER)]
        if found.returncode or len(directories) != 1 or directories[0] not in CANDIDATES:
            report['errors'].append('No unambiguous directory; SCP was not attempted')
            return report
        remote_dir = directories[0]
        report['remote_directory'] = remote_dir
        files = session / 'files'
        files.mkdir(mode=0o700)
        command = scp_command(target, remote_dir, files)
        report['scp_command'] = command
        print('Скачивается весь ' + remote_dir + ' одним SCP-вызовом.', flush=True)
        print(shlex.join(command), flush=True)
        # Inherit terminal for SCP progress; preserve its diagnostics in a file.
        with (session / 'scp.stderr').open('wb') as stderr:
            copied = subprocess.run(command, stderr=stderr, timeout=600)
        report['scp_exit'] = copied.returncode
        folder = files / remote_dir.rsplit('/', 1)[1]
        report['files'] = inventory(files)
        report['errors'].extend(validate_libraries(folder))
        if copied.returncode:
            report['errors'].append('SCP failed; no per-file fallback or retry')
        report['complete'] = not report['errors']
    except (OSError, subprocess.TimeoutExpired) as error:
        report['errors'].append(str(error))
    finally:
        (session / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--target', default='mmi')
    parser.add_argument('--dry-run', action='store_true', help='Print commands; no connection')
    args = parser.parse_args()
    if not re.fullmatch(r'[A-Za-z0-9_][A-Za-z0-9_.@-]*', args.target):
        parser.error('Invalid SSH target')
    if args.dry_run:
        print(shlex.join(['ssh', '-T', *OPTIONS, args.target, discovery_command()]))
        print(shlex.join(scp_command(args.target, '/lib', Path('CAPTURE/files'))))
        print('SCP source will be the directory returned by discovery.')
        return 0
    os.umask(0o077)
    logs = ROOT / 'local_logs'
    logs.mkdir(exist_ok=True)
    session = Path(tempfile.mkdtemp(prefix='p5092-comm-libraries.', dir=logs))
    print('Сбор: ' + str(session), flush=True)
    report = collect(args.target, session)
    print('COMPLETE' if report['complete'] else 'INCOMPLETE')
    for error in report['errors']:
        print(error)
    print('Результат: ' + str(session))
    return 0 if report['complete'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
