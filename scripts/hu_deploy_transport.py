#!/usr/bin/env python3
"""Bound deploy.sh SSH/SCP calls on the Mac; never retry ambiguous writes."""
import subprocess
import sys

from hu_remote import SSH_OPTIONS, SSH_TIMEOUT_SECONDS


def execute(args, capture=False):
    """Returns (exit code, stdout text or None). Never retries."""
    if not args or args[0] not in ('ssh', 'scp'):
        print('Usage: hu_deploy_transport.py ssh|scp ARGS...', file=sys.stderr)
        return 2, None
    tool, *operands = args
    argv = [tool, *(['-T'] if tool == 'ssh' else ['-O']),
            *SSH_OPTIONS, *operands]
    try:
        # No deployment command consumes stdin. Inherit output for live progress
        # unless the caller parses it; stderr always stays on the terminal.
        result = subprocess.run(argv, stdin=subprocess.DEVNULL, timeout=SSH_TIMEOUT_SECONDS,
                                stdout=subprocess.PIPE if capture else None,
                                text=True if capture else None)
        return result.returncode, result.stdout if capture else None
    except subprocess.TimeoutExpired:
        print('STOP: ' + tool + ' exceeded ' + str(SSH_TIMEOUT_SECONDS) +
              ' seconds. Remote completion is unknown; do not repeat installation '
              'or reboot before checking its state. No automatic retry.', file=sys.stderr)
        return 124, None
    except OSError as exc:
        print('STOP: ' + str(exc), file=sys.stderr)
        return 1, None


def main(args=None):
    args = sys.argv[1:] if args is None else args
    return execute(args)[0]


def capture(args):
    return execute(args, capture=True)


if __name__ == '__main__':
    raise SystemExit(main())
