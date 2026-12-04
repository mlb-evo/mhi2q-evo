#!/usr/bin/env python3
"""Shared btstack deployment, recovery and hook-load verification for wireless CarPlay."""
import json
from pathlib import Path
import re
import uuid

from hu_remote import Remote, sha, q, save_state, read_files
import sys
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from tools.firmware.inspect_p5092_wireless_integration import BT_STACK_HASH

ROOT = Path(__file__).resolve().parents[1]
TARGET = '/mnt/app/eso/bin/apps/btstack'
ACTIVE = '/eso/bin/apps/btstack'
ORIGINAL = '/mnt/app/root/hooks/btstack'
LIBRARY = '/mnt/app/root/hooks/libbt_loader_probe.so'
ARM = '/mnt/app/root/hooks/bt_loader_probe.arm'
LOG = '/tmp/bt_loader_probe.log'
LAUNCH_LOG = '/tmp/bt_loader_launcher.log'
LOCK = TARGET + '.loader-lock'


class LoggedRemote(Remote):
    """Persist commands and failures, never binary upload/download contents."""
    def __init__(self, target, folder):
        super().__init__(target)
        self.transcript = folder / 'ssh-commands.log'

    def run(self, command, data=None, *, read_only=False):
        with self.transcript.open('a') as out:
            out.write('COMMAND: ' + command + '\n')
            if data is not None:
                out.write('UPLOAD_BYTES: %d\n' % len(data))
            out.flush()
            try:
                result = super().run(command, data, read_only=read_only)
            except (OSError, RuntimeError) as exc:
                out.write('FAILED: ' + str(exc) + '\n')
                if hasattr(exc, 'stdout'):
                    failure_id = uuid.uuid4().hex
                    for suffix in ('stdout', 'stderr'):
                        path = self.transcript.parent / ('ssh-failure-' + failure_id + '.' + suffix)
                        path.write_bytes(getattr(exc, suffix, b''))
                        path.chmod(0o600)
                        out.write('FAILURE_OUTPUT: ' + str(path) + '\n')
                raise
            out.write('SUCCESS: received %d bytes\n' % len(result))
            return result


def process_command():
    return ('pidin ar | while read pid exe rest; do case "$exe" in '
            '*/btstack|btstack) echo "$pid $exe";; esac; done')


def guard(state):
    return 'test -f %s; test ! -L %s; test "$(cat %s)" = %s; ' % (
        q(LOCK), q(LOCK), q(LOCK), q(state['token']))


def acquire(remote, state):
    remote.run('mount -uw /net/mmx/mnt/app; '
               'if (set -C; echo %s > %s); then :; else '
               'if [ -e %s ]; then echo "Installer lock exists" >&2; '
               'else echo "Cannot create installer lock" >&2; fi; exit 1; fi' %
               (q(state['token']), q(LOCK), q(LOCK)))


def release(remote, state):
    remote.run(guard(state) + 'rm -f ' + q(LOCK) + '; sync')


def verify(remote, path, expected):
    if remote.read(path) != expected:
        raise RuntimeError('Byte comparison failed: ' + path)


def verify_batch(remote, state, files, prefix=''):
    """One framed readback; a mutating prefix is never automatically retried."""
    commands = [guard(state)]
    if prefix:
        commands.append(prefix)
    expected = bytearray()
    for path, data in files:
        marker = 'BT_VERIFY_' + uuid.uuid4().hex
        commands.append('test -f %s; test ! -L %s; cat %s; echo; echo %s' %
                        (q(path), q(path), q(path), q(marker)))
        expected.extend(data)
        expected.extend(('\n' + marker + '\n').encode())
    actual = remote.run(' '.join(cmd.rstrip('; ') + ';' for cmd in commands),
                        read_only=not bool(prefix))
    if actual != bytes(expected):
        raise RuntimeError('Batch byte comparison failed: ' + ', '.join(path for path, _ in files))


def copy_bundle_file(remote, state, source, destination, metadata=None):
    directory, name = source.rsplit('/', 1)
    command = guard(state) + 'cd %s; sh ./install_payload.sh %s %s' % (
        q(directory), q(name), q(destination))
    if metadata is not None:
        command += ' ' + q(metadata)
    remote.run(command)


def replace(remote, state, expected, replacement, source=None):
    stage = TARGET + '.loader-stage.' + state['token'] + '.' + uuid.uuid4().hex
    verify(remote, TARGET, expected)
    # Preserve stock executable permissions/ownership, never modify a mapped inode.
    if source is None:
        remote.run(guard(state) + 'test ! -e %s; test ! -L %s; cp -p %s %s; cat > %s' %
                   (q(stage), q(stage), q(ORIGINAL), q(stage), q(stage)), replacement)
    else:
        copy_bundle_file(remote, state, source, stage, ORIGINAL)
    stock = expected if sha(expected) == BT_STACK_HASH else replacement
    if sha(stock) != BT_STACK_HASH:
        raise RuntimeError('Replacement requires known stock bytes')
    # Host checks before mutation; the cooperating lock does not exclude arbitrary writers.
    verify_batch(remote, state, [(stage, replacement), (TARGET, expected), (ORIGINAL, stock)])
    # Check both filesystem views without two more SSH handshakes after rename.
    verify_batch(remote, state, [(TARGET, replacement), (ACTIVE, replacement)],
                 prefix='mv -f %s %s; sync' % (q(stage), q(TARGET)))


def matching_restored_session(target, snapshot, candidates):
    """Match retained bytes and arm ownership, never session file timestamps."""
    matches = []
    for candidate in candidates:
        state, original, library = candidate
        if (state['phase'] == 'restored' and state['target'] == target and
                snapshot[ORIGINAL] == original and snapshot[LIBRARY] == library):
            matches.append(candidate)
    if not matches:
        details = ', '.join(path + ' sha256=' + sha(snapshot[path])
                            for path in (ORIGINAL, LIBRARY))
        raise RuntimeError('No restored session matches retained deployment artifacts: ' + details)
    for candidate in matches:
        if snapshot[ARM] in (None, (candidate[0]['token'] + '\n').encode()):
            print('Восстановленная сессия совпала по файлам: token=' + candidate[0]['token'] +
                  ' library_sha256=' + sha(candidate[2]), flush=True)
            return candidate
    raise RuntimeError('Foreign residual arm; no matching restored session owns it')


def install(remote, folder, payloads, reuse=None, *, reuse_candidates=None):
    if reuse is not None and reuse_candidates is not None:
        raise ValueError('Choose explicit reuse or automatic restored candidates')
    # No process stop/kill; only the next ordinary startup uses the launcher.
    preflight = ('test "$(uname -s)" = QNX || { echo "Expected QNX" >&2; exit 1; }; '
               'test -d /mnt/app/root/hooks || { echo "Missing hooks directory" >&2; exit 1; }; '
               'test -d /mnt/persist || { echo "Missing persist directory" >&2; exit 1; }; '
               'test -w /mnt/persist || { echo "Persist directory is not writable" >&2; exit 1; }; '
               'for tool in cat cp mv sync mount rm pidin; do '
               'command -v "$tool" >/dev/null || { echo "Missing utility: $tool" >&2; exit 1; }; done')
    processes = remote.run(preflight + '; ' + process_command(), read_only=True).decode().splitlines()
    if (len(processes) != 1 or len(processes[0].split()) != 2 or
            processes[0].split()[1] not in ('/eso/bin/apps/btstack', './bin/apps/btstack', TARGET)):
        raise RuntimeError('Expected exactly one stock btstack process; customer/unknown startup refused')
    absent = (LOCK,) if reuse or reuse_candidates else (ORIGINAL, LIBRARY, ARM, LOCK)
    snapshot = read_files(remote, [TARGET, ACTIVE, ORIGINAL, LIBRARY, ARM, LOCK],
                          optional=absent + (ARM,))
    for path in absent:
        if snapshot[path] is not None:
            raise RuntimeError('Existing deployment/recovery file; do not overwrite: ' + path)
    original = snapshot[TARGET]
    if sha(original) != BT_STACK_HASH:
        raise ValueError('Unsupported or already modified btstack')
    if snapshot[ACTIVE] != original:
        raise RuntimeError('Active btstack differs from boot file')
    if reuse_candidates:
        reuse = matching_restored_session(remote.target, snapshot, reuse_candidates)
    if reuse:
        prior_state, prior_original, prior_library = reuse
        if prior_state['phase'] != 'restored' or prior_state['target'] != remote.target:
            raise ValueError('Reuse requires restored session on the same target')
        for path, expected in ((ORIGINAL, prior_original), (LIBRARY, prior_library)):
            if snapshot[path] != expected:
                raise RuntimeError('Restored deployment artifacts changed: ' + path +
                                   ' expected_sha256=' + sha(expected) +
                                   ' actual_sha256=' + sha(snapshot[path]))
        if snapshot[ARM] not in (None, (prior_state['token'] + '\n').encode()):
            raise RuntimeError('Foreign residual arm')
    (folder / 'original.bin').write_bytes(original)
    if snapshot[LIBRARY] is not None:
        (folder / 'libbt_loader_probe.so.original').write_bytes(snapshot[LIBRARY])
    if snapshot[ARM] is not None:
        (folder / 'bt_loader_probe.arm.original').write_bytes(snapshot[ARM])
    state = {'token': uuid.uuid4().hex, 'target': remote.target, 'phase': 'prepared',
             'probe_kind': 'wireless-check',
             'stock_sha256': sha(original),
             'launcher_sha256': sha(payloads['bt_loader_launcher']),
             'library_sha256': sha(payloads['libbt_loader_probe.so'])}
    arm = (state['token'] + '\n').encode()
    (folder / 'bt_loader_probe.arm').write_bytes(arm)
    save_state(folder, state)  # Recovery information before ANY remote write.
    for filename, destination, purpose in (
            ('bt_loader_launcher', TARGET, 'launcher следующего штатного запуска'),
            ('libbt_loader_probe.so', LIBRARY, 'библиотека wireless-теста'),
            ('bt_loader_probe.arm', ARM, 'токен новой сессии')):
        print('BT: ' + str(folder / filename) + ' -> ' + destination + ' (' + purpose + ')',
              flush=True)
    acquire(remote, state)
    if reuse:
        # Refresh under the acquired lock before any reuse/arm cleanup.
        locked = read_files(remote, [TARGET, ACTIVE, ORIGINAL, LIBRARY, ARM],
                            optional=(ARM,), prefix=guard(state).rstrip('; '))
        for path, expected in ((TARGET, original), (ACTIVE, original),
                               (ORIGINAL, prior_original), (LIBRARY, prior_library)):
            if locked[path] != expected:
                raise RuntimeError('Reuse artifact changed under lock: ' + path)
        if locked[ARM] is not None:
            if locked[ARM] != (prior_state['token'] + '\n').encode():
                raise RuntimeError('Foreign residual arm under lock')
            remote.run(guard(state) + 'rm -f %s; sync' % q(ARM))
    # Keep the lock on failure. Restore explicitly resumes this same session.
    if not reuse:
        remote.run(guard(state) + '(set -C; : > %s); cp -p %s %s' %
                   (q(ORIGINAL), q(TARGET), q(ORIGINAL)))
    verify(remote, ORIGINAL, original)
    staged = remote.upload_bundle(folder, dict(payloads, **{'bt_loader_probe.arm': arm}))
    if reuse and prior_library == payloads['libbt_loader_probe.so']:
        # The restored session's artifact was verified above. Check again under
        # the lock, then retain the identical inode instead of uploading/renaming.
        verify(remote, LIBRARY, payloads['libbt_loader_probe.so'])
        print('Библиотека уже совпадает с bundle; повторная загрузка и замена не нужны.', flush=True)
    elif reuse:
        # New inode: do not overwrite a library that might still be mapped.
        stage = LIBRARY + '.stage.' + state['token']
        copy_bundle_file(remote, state, staged['libbt_loader_probe.so'], stage)
        verify(remote, stage, payloads['libbt_loader_probe.so'])
        verify(remote, LIBRARY, prior_library)
        remote.run(guard(state) + 'mv -f %s %s; sync' % (q(stage), q(LIBRARY)))
    else:
        copy_bundle_file(remote, state, staged['libbt_loader_probe.so'], LIBRARY)
        verify(remote, LIBRARY, payloads['libbt_loader_probe.so'])
    copy_bundle_file(remote, state, staged['bt_loader_probe.arm'], ARM)
    verify(remote, ARM, arm)
    verify_batch(remote, state, [(ORIGINAL, original),
                                 (LIBRARY, payloads['libbt_loader_probe.so'])])
    state['phase'] = 'ready_to_replace'
    save_state(folder, state)
    replace(remote, state, original, payloads['bt_loader_launcher'], staged['bt_loader_launcher'])
    state['phase'] = 'installed'
    save_state(folder, state)
    release(remote, state)
    return state


def recover_session(remote, folder, payloads):
    """Rebuild lost local state from a verified live installation; no HU writes.

    Require a trusted launcher locally and the verified stock backup. The hook
    is captured as data only: collect/restore never execute or upload it.
    """
    if (folder / 'state.json').exists():
        raise ValueError('Recovery must use a new local session folder')
    paths = [TARGET, ACTIVE, ORIGINAL, LIBRARY, ARM, LOCK]
    snapshot = read_files(remote, paths, optional=(ARM, LOCK))
    if sha(snapshot[ORIGINAL]) != BT_STACK_HASH:
        raise ValueError('Recovery: saved btstack backup is not the verified P5092 original')
    launcher = payloads['bt_loader_launcher']
    library = snapshot[LIBRARY]
    if snapshot[TARGET] != launcher or snapshot[ACTIVE] != launcher:
        raise ValueError('Recovery: installed launcher differs from the local bundle; '
                         'use --bundle-dir with the bundle that was installed')
    library_source = 'local-bundle'
    if library != payloads['libbt_loader_probe.so']:
        if (not 52 <= len(library) <= 1024 * 1024 or library[:6] != b'\x7fELF\1\1' or
                library[18:20] != b'\x28\0'):
            raise ValueError('Recovery: installed library is not an ARM ELF capture')
        library_source = 'installed-capture'
        for candidate in sorted(folder.parent.glob('wireless-receiver.*/state.json')):
            try:
                prior, unused_stock, prior_launcher, prior_library = session(candidate.parent)
            except (OSError, ValueError, KeyError):
                continue
            if (prior.get('target') == remote.target and prior_launcher == launcher and
                    prior_library == library):
                library_source = str(candidate.parent.resolve())
                break
    token_data = snapshot[ARM] or snapshot[LOCK]
    if token_data is None or not re.fullmatch(b'[0-9a-f]{32}\n', token_data):
        raise ValueError('Recovery: no valid installed arm/lock token')
    if any(snapshot[path] not in (None, token_data) for path in (ARM, LOCK)):
        raise ValueError('Recovery: arm and installer lock have different tokens')
    # Refuse a changing installation rather than saving a mixed snapshot.
    if read_files(remote, paths, optional=(ARM, LOCK)) != snapshot:
        raise ValueError('Recovery: installation changed during capture; no session saved')
    state = {'token': token_data[:-1].decode('ascii'), 'target': remote.target,
             'phase': 'installed', 'probe_kind': 'wireless-check',
             'stock_sha256': sha(snapshot[ORIGINAL]),
             'launcher_sha256': sha(launcher), 'library_sha256': sha(library),
             'recovered_library_source': library_source,
             'recovered_from_installed_files': True}
    if library_source != 'local-bundle':
        # Current build metadata must not describe an older installed hook.
        for name in ('bundle-manifest.json', 'video-profile.json', 'receiver-identity.bin'):
            path = folder / name
            if path.exists():
                path.unlink()
        print('Recovery: сохранена установленная библиотека; источник: ' + library_source,
              flush=True)
    for name, data in (('original.bin', snapshot[ORIGINAL]),
                       ('bt_loader_launcher', launcher),
                       ('libbt_loader_probe.so', library),
                       ('bt_loader_probe.arm', token_data)):
        (folder / name).write_bytes(data)
    if snapshot[LOCK] is not None:
        (folder / 'installer-lock.captured').write_bytes(snapshot[LOCK])
    save_state(folder, state)
    return state


def session(folder):
    if not (folder / 'state.json').is_file():
        raise ValueError('В этой папке нет state.json: это не готовая сессия для collect/restore. '
                         'Проверьте результат install; не создавайте state.json вручную.')
    state = json.loads((folder / 'state.json').read_text())
    if not re.fullmatch('[0-9a-f]{32}', state['token']):
        raise ValueError('Invalid session token')
    original = (folder / 'original.bin').read_bytes()
    launcher = (folder / 'bt_loader_launcher').read_bytes()
    library = (folder / 'libbt_loader_probe.so').read_bytes()
    if (sha(original) != BT_STACK_HASH or sha(original) != state['stock_sha256'] or
            sha(launcher) != state['launcher_sha256'] or sha(library) != state['library_sha256']):
        raise ValueError('Session file integrity failed')
    return state, original, launcher, library


def restore(remote, folder, state, original, launcher):
    if state.get('firewall_required'):
        raise ValueError('Legacy wireless PF sessions are no longer supported')
    if remote.exists(LOCK):
        lock = remote.read(LOCK)
        if lock != (state['token'] + '\n').encode():
            owner = (lock[:-1].decode('ascii')
                     if re.fullmatch(b'[0-9a-f]{32}\n', lock) else None)
            matches = []
            if owner:
                for candidate in sorted(folder.parent.glob('*/state.json')):
                    try:
                        saved = json.loads(candidate.read_text())
                    except (OSError, ValueError):
                        continue
                    if (saved.get('token') == owner and
                            saved.get('target') == state['target']):
                        matches.append(str(candidate.parent.resolve()))
            raise RuntimeError(
                'Foreign installer lock; refusing restore: ' + LOCK +
                '\nExpected session token: ' + state['token'] +
                '\nLock owner token: ' + (owner or 'invalid format') +
                '\nLocal owner sessions: ' + (', '.join(matches) or 'none found') +
                '\nLock retained; no deployment files changed.')
        # A surviving lock does not mean the install-time rw mount survived reboot.
        remote.run(guard(state) + 'mount -uw /net/mmx/mnt/app; ' + guard(state))
    else:
        acquire(remote, state)
    snapshot = read_files(remote, [TARGET, ORIGINAL, ARM], optional=(ORIGINAL, ARM),
                          prefix=guard(state).rstrip('; '))
    current = snapshot[TARGET]
    if current not in (original, launcher):
        raise RuntimeError('Target changed outside this session; refusing restore')
    if current != original and snapshot[ORIGINAL] != original:
        raise RuntimeError('Original backup changed; refusing restore')
    arm_present = snapshot[ARM] is not None
    if arm_present and snapshot[ARM] != (state['token'] + '\n').encode():
        raise RuntimeError('Foreign arm; refusing restore')
    if current != original:
        print('BT restore: ' + str(folder / 'original.bin') + ' -> ' + TARGET +
              ' (полный штатный btstack; в upload-bundle файл btstack.original)',
              flush=True)
        staged = remote.upload_bundle(folder, {'btstack.original': original})
        replace(remote, state, launcher, original, staged['btstack.original'])
    if 'arm_before_restore' not in state:
        state['arm_before_restore'] = 'present' if arm_present else 'absent'
        save_state(folder, state)
    if arm_present:
        remote.run(guard(state) + 'test ! -L {0}; test "$(cat {0})" = {1}; '
                   'rm -f {0}; sync'.format(q(ARM), q(state['token'])))
    state['phase'] = 'restore_verified'
    save_state(folder, state)
    release(remote, state)
    state['phase'] = 'restored'
    save_state(folder, state)
    # Retain backup and library: a running process may still map these files.


def summarize_hook_load(log, processes, state):
    lines = log.decode('ascii', errors='replace').splitlines()
    fields = {}
    for line in lines:
        if '=' in line:
            key, value = line.split('=', 1)
            if key in fields:
                return False, 'INCOMPLETE: repeated log fields\n'
            fields[key] = value
    pid = fields.get('pid', '')
    live = processes.decode(errors='replace').splitlines()
    # pidin arguments reports argv, which our exec deliberately preserves.
    allowed = (ORIGINAL, TARGET, '/eso/bin/apps/btstack', './bin/apps/btstack')
    checks = {
        'constructor_log_missing_or_empty': bool(log.strip()),
        'log_version_mismatch': fields.get('bt_loader_probe') == 'v1',
        'session_token_mismatch': fields.get('token') == state['token'],
        'invalid_pid': pid.isdigit() and int(pid) > 0,
        'preload_not_restored': fields.get('preload_restored') == '1',
        'bt_symbol_not_matched': fields.get('bt_symbol_match') == '1',
        'cm_symbol_not_matched': fields.get('cm_symbol_match') == '1',
        'constructor_incomplete': lines.count('complete sdk_calls=0') == 1,
        'live_pid_not_matched': any(live == [pid + ' ' + path] for path in allowed),
    }
    failures = [key for key, passed in checks.items() if not passed]
    if not log.strip():
        failures = ['constructor_log_missing_or_empty']
    okay = not failures
    return okay, ('%s\nPassive constructor and current process: %s\n'
                  'Reasons: %s\n'
                  'This verifies hook loading only, not the wireless session.\n' %
                  ('COMPLETE' if okay else 'INCOMPLETE', 'matched' if okay else 'not confirmed',
                   ', '.join(failures) if failures else 'none'))
