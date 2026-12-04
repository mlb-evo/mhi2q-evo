#!/usr/bin/env python3
"""Read-only P5092 AP GET capture; keep all output containing credentials private."""
import argparse
import datetime
import json
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
UAPUTL = '/mnt/app/armle/sbin/uaputl'
# Argument-free GETs documented by saved P5092 `use uaputl` output.
QUERIES = ('sys_config', 'sys_cfg_ssid', 'sys_cfg_channel',
           'sys_cfg_wpa_passphrase', 'sys_cfg_protocol', 'sys_cfg_bss_status')
SSH_TIMEOUT_SECONDS = 10
OUTPUT_LIMIT_BYTES = 8192


def command(query):
    if query not in QUERIES:
        raise ValueError('Unsupported GET query')
    return '[ -x ' + UAPUTL + ' ] || exit 127; exec ' + UAPUTL + ' ' + query


def collect(target):
    output_root = ROOT / 'local_logs'
    output_root.mkdir(exist_ok=True)
    folder = Path(tempfile.mkdtemp(prefix='wifi-credentials.', dir=output_root))
    results = []
    for query in QUERIES:
        argv = ['ssh', '-T', '-o', 'BatchMode=yes', '-o', 'ConnectTimeout=5',
                '-o', 'ServerAliveInterval=2', '-o', 'ServerAliveCountMax=1',
                '-o', 'ControlMaster=no', '-o', 'ControlPath=none', target, command(query)]
        started = datetime.datetime.now(datetime.timezone.utc).isoformat()
        # Files avoid printing credentials and buffering remote output in memory.
        paths = [folder / (query + suffix) for suffix in ('.stdout', '.stderr')]
        with paths[0].open('wb') as stdout, paths[1].open('wb') as stderr:
            for path in paths:
                path.chmod(0o600)
            try:
                code = subprocess.run(argv, stdout=stdout, stderr=stderr,
                                      timeout=SSH_TIMEOUT_SECONDS).returncode
            except subprocess.TimeoutExpired:
                code = 124
            except OSError:
                code = 127
        sizes = [path.stat().st_size for path in paths]
        valid = code == 0 and 0 < sizes[0] <= OUTPUT_LIMIT_BYTES and sizes[1] <= OUTPUT_LIMIT_BYTES
        results.append({'query': query, 'ssh_exit': code, 'stdout_bytes': sizes[0],
                        'stderr_bytes': sizes[1], 'within_limits': valid, 'started_utc': started})
        if code in (255, 124, 127):
            break
    complete = len(results) == len(QUERIES) and all(item['within_limits'] for item in results)
    report = {'complete': complete,
              'scope': 'Argument-free GETs; separate non-atomic samples; no AP changes',
              'meaning': 'COMPLETE is acquisition only, not verified runtime credentials',
              'results': results}
    (folder / 'capture.json').write_text(json.dumps(report, indent=2) + '\n')
    summary = ('COMPLETE' if complete else 'INCOMPLETE') + '\n'
    summary += 'Read-only Wi-Fi GET capture; credentials retained privately, not printed.\n'
    summary += 'Runtime output format and credential usability still need validation.\n'
    (folder / 'SUMMARY.txt').write_text(summary)
    return complete, folder, summary


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--target', default='mmi')
    parser.add_argument('--show-command', action='store_true', help='offline; no connection')
    args = parser.parse_args()
    if not args.target or args.target.startswith('-') or any(c.isspace() for c in args.target):
        parser.error('Invalid SSH target')
    if args.show_command:
        for query in QUERIES:
            print(shlex.join(['ssh', '-T', args.target, command(query)]))
        return
    complete, folder, summary = collect(args.target)
    print(summary.strip())
    print('Логи сохранены: ' + str(folder))
    if not complete:
        raise SystemExit(1)


if __name__ == '__main__':
    main()
