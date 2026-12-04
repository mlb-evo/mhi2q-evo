"""Shared host-side SSH transport and deployment state storage for the HU.

Read-only operations may retry connection failures; mutations run once.
No command-line entry point or component-specific install/restore policy.
"""
import hashlib
import json
from pathlib import Path
import shutil
import shlex
import subprocess
import sys
import time
import uuid

q = shlex.quote

SSH_TIMEOUT_SECONDS = 180
SSH_OPTIONS = ['-o', 'BatchMode=yes', '-o', 'ConnectTimeout=8',
               '-o', 'ServerAliveInterval=5', '-o', 'ServerAliveCountMax=3',
               '-o', 'ControlMaster=no', '-o', 'ControlPath=none']


class RemoteCommandError(RuntimeError):
    """Keep private failure output available to the caller without printing it."""
    def __init__(self, message, stdout=b'', stderr=b''):
        super().__init__(message)
        self.stdout = stdout or b''
        self.stderr = stderr or b''


def read_files(remote, paths, *, optional=(), prefix=''):
    """One read-only, binary-preserving snapshot; reject partial/ambiguous frames.

    Prefix may contain read-only checks, with no stdout. Optional absent files
    are distinct from empty files; symlinks and non-regular files are refused.
    """
    paths = list(dict.fromkeys(paths))
    marker = 'HU_FILES_' + uuid.uuid4().hex
    commands = [prefix + '; ' if prefix else '']
    for path in paths:
        name = q(path)
        commands.append('test ! -L {0}; if [ -e {0} ]; then test -f {0}; '
                        'echo PRESENT; cat {0}; else '.format(name))
        commands.append('echo ABSENT; ' if path in optional else
                        'echo ' + q('Missing file: ' + path) + ' >&2; exit 1; ')
        commands.append('fi; echo; echo ' + marker + '; ')
    raw = remote.run(''.join(commands), read_only=True)
    parts = raw.split(('\n' + marker + '\n').encode())
    if len(parts) != len(paths) + 1 or parts[-1] != b'':
        raise RuntimeError('Incomplete or ambiguous file snapshot')
    result = {}
    for path, part in zip(paths, parts):
        if part.startswith(b'PRESENT\n'):
            result[path] = part[len(b'PRESENT\n'):]
        elif part == b'ABSENT\n' and path in optional:
            result[path] = None
        else:
            raise RuntimeError('Invalid file snapshot record: ' + path)
    return result


def sha(data):
    return hashlib.sha256(data).hexdigest()


class Remote:
    def __init__(self, target):
        if not target or target.startswith('-') or any(c.isspace() for c in target):
            raise ValueError('Некорректный SSH target')
        self.target = target

    def run(self, command, data=None, *, read_only=False):
        if read_only and data is not None:
            raise ValueError('Read-only retry cannot carry upload data')
        attempts = 3 if read_only else 1
        # Diagnostic scripts can exceed the old QNX shell command-line buffer.
        # Keep a short argv and feed complete statements over stdin. Explicit
        # upload data remains forbidden for read-only calls; mutations are unchanged.
        stdin = ('set -eu\n' + command + '\n').encode() if read_only else data
        argv = ['ssh', '-T', *SSH_OPTIONS, self.target,
                'sh -s' if read_only else 'set -eu; ' + command]
        for attempt in range(attempts):
            print('\n[SSH {0}/{1}] {2}'.format(
                attempt + 1, attempts, ' '.join(q(arg) for arg in argv)),
                file=sys.stderr, flush=True)
            if data is not None:
                print('[stdin: {0} байт; содержимое не выводится]'.format(len(data)),
                      file=sys.stderr, flush=True)
            try:
                result = subprocess.run(argv, input=stdin, stdout=subprocess.PIPE,
                                        stderr=subprocess.PIPE, timeout=SSH_TIMEOUT_SECONDS)
            except subprocess.TimeoutExpired as exc:
                if attempt + 1 == attempts:
                    raise RemoteCommandError('SSH timeout after {0} attempt(s)\nКоманда: {1}'.format(
                        attempts, command), exc.stdout, exc.stderr) from None
            else:
                if result.returncode == 0:
                    return result.stdout
                if result.returncode != 255 or attempt + 1 == attempts:
                    detail = result.stderr.decode(errors='replace').strip()
                    raise RemoteCommandError('SSH/remote exit={0}\nКоманда: {1}\n{2}'.format(
                        result.returncode, command, detail or '(stderr пуст)'),
                        result.stdout, result.stderr)
            # Failed transfer bytes are discarded; every retry starts a fresh SSH.
            print('Обрыв SSH при чтении/проверке. Повтор {0}/{1} через {2} с.'.format(
                attempt + 2, attempts, 2 * (attempt + 1)), file=sys.stderr, flush=True)
            time.sleep(2 * (attempt + 1))

    def read(self, path):
        return self.run('if [ ! -f {0} ] || [ -L {0} ]; then '
                        'echo {1} >&2; exit 1; fi; cat {0}'.format(
                            q(path), q('Missing or symlinked regular file: ' + path)), read_only=True)

    def exists(self, path):
        return self.run('if [ -e {0} ] || [ -L {0} ]; then echo yes; fi'.format(q(path)), read_only=True).strip() == b'yes'

    def upload_new(self, path, data):
        self.run('(set -C; cat > ' + q(path) + ')', data)
        if self.read(path) != data:
            raise RuntimeError('Readback mismatch: ' + path)

    def upload_bundle(self, folder, files):
        """One recursive upload and one grouped readback; never retry writes."""
        bundle = Path(folder) / ('wcp-bundle-' + uuid.uuid4().hex)
        bundle.mkdir(mode=0o700)
        for name, data in files.items():
            if Path(name).name != name or name in ('', '.', '..'):
                raise ValueError('Invalid bundle filename')
            (bundle / name).write_bytes(data)
            (bundle / name).chmod(0o600)
        shutil.copyfile(Path(__file__).resolve().parents[1] /
                        'deploy/wireless/install_payload.sh', bundle / 'install_payload.sh')
        remote_dir = '/mnt/app/root/hooks/' + bundle.name
        self.run('test -d /mnt/app/root/hooks; test ! -e {0}; test ! -L {0}'.format(q(remote_dir)))
        readback = bundle.parent / (bundle.name + '-readback')
        readback.mkdir(mode=0o700)
        for operands in (['-r', str(bundle), self.target + ':/mnt/app/root/hooks/'],
                         ['-r', self.target + ':' + remote_dir, str(readback) + '/']):
            try:
                subprocess.run(['scp', '-O', *SSH_OPTIONS, *operands],
                               stdin=subprocess.DEVNULL, check=True, timeout=SSH_TIMEOUT_SECONDS)
            except (subprocess.CalledProcessError, subprocess.TimeoutExpired) as exc:
                raise RuntimeError('Bundle SCP failed; no retry or per-file fallback. '
                                   'Retain the session and use its restore command: ' + str(exc)) from exc
        received = readback / bundle.name
        if received.is_symlink() or not received.is_dir():
            raise RuntimeError('Invalid bundle readback directory')
        if {p.name for p in received.iterdir()} != {p.name for p in bundle.iterdir()}:
            raise RuntimeError('Bundle readback file list mismatch')
        for source in bundle.iterdir():
            dest = received / source.name
            if dest.is_symlink() or not dest.is_file() or dest.read_bytes() != source.read_bytes():
                raise RuntimeError('Bundle readback mismatch: ' + source.name)
        return {name: remote_dir + '/' + name for name in files}


def save_state(directory, state):
    temp = directory / 'state.new'
    temp.write_text(json.dumps(state, indent=2) + '\n')
    temp.replace(directory / 'state.json')
