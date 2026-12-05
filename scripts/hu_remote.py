"""Shared host-side SSH transport for the HU.

Read-only operations may retry connection failures; mutations run once.
No command-line entry point or component-specific install/restore policy.
"""
import shlex
import subprocess
import sys
import time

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
