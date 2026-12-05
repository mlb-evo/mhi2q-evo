#!/usr/bin/env python3
"""User-invoked native SI deployment. Agent tests use mocked transport only."""
import argparse
import hashlib
import json
from pathlib import Path
import secrets
import shlex
import shutil
import sys
import subprocess

from hu_deploy_transport import main as transport, capture as transport_capture
from verify_native_wireless_readback import PFS, VIDEOS, verify
import unified_manager_bundle as unified_bundle
import single_profile_bundle as single

ROOT = Path(__file__).resolve().parents[1]
SESSION_KIND = 'p5092-native-wireless-v1'
SYSTEM_LOG = 'native-system.log'
MANAGER_FALLBACK_LOG = 'carplay-manager-fallback.log'
INSTALL_LOCKS = ('/tmp/carplay_video_auto.install-lock',
                 '/mnt/app/eso/bin/apps/btstack.loader-lock',
                 '/mnt/app/root/hooks/carplay-manager.install-lock')
LOGS = ('carplay-si-loader.log', 'carplay-si-hook.log', 'bt_loader_launcher.log',
        'bt_loader_probe.log', 'bt_sdp_probe.log', 'bt_wireless_receiver.log',
        'carplay_java.log', 'carplay_java.log.1',
        'carplay_video_start.log', 'carplay_video_service.log',
        'carplay_video_service.log.1', 'carplay_video_probe.log',
        'carplay_video_probe.log.1', 'carplay-manager.log', 'maneuver_render.log')


def run(tool, *args):
    code = transport([tool, *args])
    if code:
        raise RuntimeError('%s failed (%s); completion may be unknown. Session retained; no automatic retry.' % (tool, code))


def save(session, state):
    path = session / 'state.json'
    temporary = session / 'state.json.new'
    temporary.write_text(json.dumps(state, indent=2) + '\n')
    temporary.replace(path)


def load(session):
    session = session.resolve()
    state = json.loads((session / 'state.json').read_text())
    if state.get('kind') != SESSION_KIND or state.get('target') != 'mmi':
        raise ValueError('Not a native wireless session; old BT-only sessions use their original workflow')
    token = state['token']
    if len(token) != 32 or any(c not in '0123456789abcdef' for c in token):
        raise ValueError('Invalid session token')
    session_id = state['session_id']
    if len(session_id) != 16 or any(c not in '0123456789abcdef' for c in session_id):
        raise ValueError('Invalid session identity')
    bundle = session / ('native-si-' + token + '-' + session_id)
    verify(bundle, expected=bundle)
    if (bundle / 'transaction-token').read_text().strip() != token:
        raise ValueError('Session/bundle token mismatch')
    return session, state, bundle


def current_sessions(root=ROOT):
    candidates = []
    for path in (root / 'local_logs').glob('native-si-deploy.*/state.json'):
        state = json.loads(path.read_text())
        if state.get('kind') != SESSION_KIND or state.get('phase') in ('restored', 'superseded'):
            continue
        bundle = path.parent / ('native-si-' + state['token'] + '-' + state['session_id'])
        if single.is_single(bundle):
            candidates.append((path.parent.resolve(), state))
    # A verified successor or an interrupted update owns subsequent recovery.
    parents = {state['previous_session'] for _, state in candidates
               if 'previous_session' in state and state['phase'] != 'prepared'}
    return [(path, state) for path, state in candidates if str(path) not in parents]


def select(session=None, root=ROOT):
    if session:
        return load(session)
    candidates = current_sessions(root)
    installed = [path for path, state in candidates if state['phase'] == 'installed']
    # Historical failed attempts must not hide the one confirmed installation.
    choices = installed if installed else [path for path, _ in candidates]
    if len(choices) != 1:
        raise ValueError('Expected one current native SI session; specify --session PATH')
    return load(choices[0])


def new_session(root=ROOT):
    source = root / 'build/p5092-native-wireless'
    verify(source, expected=source)
    if not unified_bundle.is_unified(source) or not single.is_single(source):
        raise ValueError('Only the SI-owned unified native wireless package may be installed')
    token = (source / 'transaction-token').read_text().strip()
    session_id = secrets.token_hex(8)
    session = root / 'local_logs' / ('native-si-deploy.' + session_id)
    session.mkdir(mode=0o700)
    bundle = session / ('native-si-' + token + '-' + session_id)
    shutil.copytree(source, bundle)
    state = {'kind': SESSION_KIND, 'target': 'mmi', 'token': token, 'session_id': session_id, 'phase': 'prepared'}
    save(session, state)
    return load(session)


def prepare_install(root=ROOT):
    candidates = current_sessions(root)
    installed = [path for path, state in candidates if state['phase'] == 'installed']
    if len(installed) > 1:
        raise ValueError('Multiple installed sessions; cannot identify the previous build')
    pending = [path for path, state in candidates if state.get('previous_session') and
               state['phase'] not in ('prepared', 'installed')]
    if pending:
        raise ValueError('Previous update is unfinished; recover with --session ' + str(pending[0]))
    previous = load(installed[0]) if installed else None
    if previous:
        old_session, old_state, old_bundle = previous
        proof = Path(old_state['readback']).resolve()
        if proof.parent != old_session:
            raise ValueError('Previous installation proof is outside its retained session')
        verify(proof, 'install', expected=old_bundle)
        source = root / 'build/p5092-native-wireless'
        verify(source, expected=source)
        single.validate_update_contract(old_bundle, source)
        for name in ('framework.json.stock.cksum',):
            if (source / name).read_bytes() != (old_bundle / name).read_bytes():
                raise ValueError('Previous installation contract differs: ' + name)
    session, state, bundle = new_session(root)
    if previous:
        # Accept only the exact payloads of the locally verified previous build.
        # No installed originals/PF policies are captured or fetched from the HU.
        # Targets the previous build did not install are expected absent.
        for name, _, _ in single.TARGETS:
            crc = single.previous_cksum(old_bundle, name, lambda data: subprocess.check_output(['cksum'], input=data))
            (bundle / (name + '.previous.cksum')).write_bytes(crc)
        (bundle / 'previous-profile').write_bytes(single.PROFILE)
        (bundle / 'previous-profile.cksum').write_bytes(
            subprocess.check_output(['cksum'], input=single.PROFILE))
        (bundle / 'SHA256SUMS').write_text(''.join(
            hashlib.sha256(path.read_bytes()).hexdigest() + '  ' + path.name + '\n'
            for path in sorted(bundle.iterdir()) if path.name != 'SHA256SUMS'))
        state['previous_session'] = str(old_session)
        save(session, state)
        verify(bundle, expected=bundle)
        print('Update over verified build: ' + str(old_session), flush=True)
    return session, state, bundle


def supersede_previous(session, state):
    if 'previous_session' not in state:
        return
    previous, old_state, _ = load(Path(state['previous_session']))
    if old_state['phase'] == 'superseded' and old_state.get('superseded_by') == str(session):
        return
    if old_state['phase'] != 'installed':
        raise ValueError('Previous session changed; new installation proof retained: ' + str(session))
    old_state['phase'] = 'superseded'
    old_state['superseded_by'] = str(session)
    save(previous, old_state)


def remote_path(bundle):
    return '/mnt/app/root/hooks/' + bundle.name


def upload(bundle, action='install'):
    # Reclaim space before the bundle needs it.
    reclaim_stale(bundle.parent)
    remote = remote_path(bundle)
    print('Whole replacement files (retained session bundle):', flush=True)
    if single.is_single(bundle):
        # Generated from the checksummed contract; the bundle carries no list.
        print(single.listing(bundle, action), flush=True)
    if action == 'install':
        if not single.is_single(bundle):
            print((bundle / 'replacement-files.tsv').read_text(), flush=True)
    elif single.is_single(bundle):
        print('Restore returns the factory state, including the stock PF profiles: after reboot '
              'they no longer allow SSH on ppp, wlan and dbg.', flush=True)
    else:
        rows = [
            ('smartphone_integrator.original', '/mnt/app/eso/bin/apps/smartphone_integrator', 'restore stock SI'),
            ('btstack.original', '/mnt/app/eso/bin/apps/btstack', 'restore stock BT'),
            ('carplay_hook.jar.original', '/mnt/app/eso/hmi/lsd/jars/carplay_hook.jar',
             'known original candidate; installer restores the matching pre-native backup'),
            ('carplay_hook.jar.alternate.original', '/mnt/app/eso/hmi/lsd/jars/carplay_hook.jar',
             'alternate original candidate; installer restores the matching pre-native backup'),
        ]
        rows += [(n + '.original', '/mnt/system/etc/' + n, 'restore reviewed PF original') for n in PFS]
        rows += [(n + '.original', '/mnt/app/root/hooks/' + n, 'restore sealed video original')
                 for n in VIDEOS if (bundle / n).is_file()]
        if unified_bundle.is_unified(bundle):
            rows += unified_bundle.restore_rows(bundle)
        print('local_file\tdestination\tpurpose\n' + ''.join('%s\t%s\t%s\n' % row for row in rows), flush=True)
        print('Restore removes the SI/BT enable tokens; persistent identity is retained.', flush=True)
        print('Upload retains the complete recovery bundle required by installer preflight.', flush=True)
    print('Retained complete local recovery bundle: ' + str(bundle), flush=True)
    # Always upload the complete retained bundle. Recovery must not depend on
    # older HU staging directories, which may already have been removed.
    upload_source = bundle
    print('Upload directory: %s -> %s' % (upload_source, remote), flush=True)
    q = shlex.quote(remote)
    command = ('set -eu; mount -uw /net/mmx/mnt/app; test -d /mnt/app/root/hooks; '
               'test ! -L {q}; if [ -e {q} ]; then test -d {q}; '.format(q=q))
    if action == 'restore' and single.is_single(bundle):
        # Old frozen installers may have left large partial proof copies.
        # Reclaim only this staging directory's proof before SCP needs space.
        token_path = q + '/transaction-token'
        token = shlex.quote((bundle / 'transaction-token').read_text().strip())
        idle = ' && '.join('test ! -e {0} && test ! -L {0}'.format(path)
                           for path in INSTALL_LOCKS)
        command += ('if {idle} && test -f {path} && test ! -L {path} '
                    '&& [ "$(cat {path})" = {token} ]; then rm -f {q}/readback.*; fi; '
                    .format(idle=idle, path=token_path, token=token, q=q))
    run('ssh', 'mmi', command + 'fi')
    # Exactly one upload connection per install/restore; never fall back to individual files.
    run('scp', '-r', str(upload_source), 'mmi:/mnt/app/root/hooks/')


def readback(session, bundle, mode):
    destination = session / ('readback-' + mode + '.' + secrets.token_hex(8))
    destination.mkdir(mode=0o700)
    print('Download installed-file verification only (readback.*): ' + str(destination), flush=True)
    run('scp', '-r', 'mmi:' + remote_path(bundle) + '/readback.*', str(destination))
    verify(destination, mode, expected=bundle)
    return str(destination)


def cleanup_restored(session, state, bundle):
    if state['phase'] != 'restored':
        raise ValueError('Cleanup requires verified restore')
    # Re-check the retained proof before deletion, including on a cleanup retry.
    proof = Path(state['readback']).resolve()
    if proof.parent != session.resolve():
        raise ValueError('Restore readback is outside the retained session')
    verify(proof, 'restore', expected=bundle)
    if state.get('remote_cleanup') == 'complete':
        return
    state['remote_cleanup'] = 'started'
    save(session, state)
    q = shlex.quote(remote_path(bundle))
    command = 'set -eu; mount -uw /net/mmx/mnt/app; trap "mount -ur /net/mmx/mnt/app" 0; '
    command += 'test ! -e /tmp/carplay_video_auto.install-lock; test ! -L /tmp/carplay_video_auto.install-lock; '
    command += 'test ! -e /mnt/app/eso/bin/apps/btstack.loader-lock; test ! -L /mnt/app/eso/bin/apps/btstack.loader-lock; '
    if unified_bundle.is_unified(bundle):
        command += 'test ! -e /mnt/app/root/hooks/carplay-manager.install-lock; test ! -L /mnt/app/root/hooks/carplay-manager.install-lock; '
    command += 'test ! -L {q}; if [ -e {q} ]; then test -d {q}; '.format(q=q)
    command += '[ "$(cat {q}/transaction-token)" = {t} ]; rm -rf {q}; fi; test ! -e {q}; test ! -L {q}'.format(q=q, t=shlex.quote(state['token']))
    try:
        run('ssh', 'mmi', command)
    except RuntimeError as exc:
        raise RuntimeError('Restore readback verified, but staging cleanup failed or is unknown. '
                           'Repeat restore with this same --session to retry cleanup only; '
                           'local bundle and readback retained. ' + str(exc)) from exc
    state['remote_cleanup'] = 'complete'
    save(session, state)
    print('Removed restored session staging bundle: ' + remote_path(bundle), flush=True)


def cleanup_installed(session, state, bundle):
    """Reclaim verified payloads, retaining the token/directory used by collect."""
    if state['phase'] not in ('installed', 'superseded'):
        raise ValueError('Cleanup requires verified installation')
    proof = Path(state['readback']).resolve()
    if proof.parent != session.resolve():
        raise ValueError('Install readback is outside the retained session')
    verify(proof, 'install', expected=bundle)
    if state.get('remote_install_cleanup') == 'complete':
        return
    state['remote_install_cleanup'] = 'started'
    save(session, state)
    remote = remote_path(bundle)
    q = shlex.quote(remote)
    # Delete only known uploaded files and verified readbacks. Keep captures,
    # unknown files and the marker; no remote glob may select sibling bundles.
    files = ' '.join(shlex.quote(remote + '/' + path.name)
                     for path in sorted(bundle.iterdir()) if path.name != 'transaction-token')
    command = 'set -eu; mount -uw /net/mmx/mnt/app; trap "mount -ur /net/mmx/mnt/app" 0; '
    command += 'test ! -e /tmp/carplay_video_auto.install-lock; test ! -L /tmp/carplay_video_auto.install-lock; '
    command += 'test ! -e /mnt/app/eso/bin/apps/btstack.loader-lock; test ! -L /mnt/app/eso/bin/apps/btstack.loader-lock; '
    command += 'test ! -e /mnt/app/root/hooks/carplay-manager.install-lock; test ! -L /mnt/app/root/hooks/carplay-manager.install-lock; '
    command += 'test ! -L {q}; if [ -e {q} ]; then test -d {q}; '.format(q=q)
    command += 'test ! -L {q}/transaction-token; [ "$(cat {q}/transaction-token)" = {t} ]; '.format(q=q, t=shlex.quote(state['token']))
    command += 'rm -f ' + files + ' ' + q + '/readback.*; fi'
    try:
        run('ssh', 'mmi', command)
    except RuntimeError as exc:
        raise RuntimeError('Installation readback verified, but staging cleanup failed or is unknown. '
                           'Run collect with this same --session to retry cleanup without reinstalling; '
                           'local bundle and readback retained. ' + str(exc)) from exc
    state['remote_install_cleanup'] = 'complete'
    save(session, state)
    print('Removed installed staging payloads (collection marker retained): ' + remote, flush=True)


def cleanup_superseded(session):
    # Migrate historical verified sessions too, without trusting HU directory names
    # alone or deleting interrupted installations and their possible recovery data.
    for path in sorted(session.parent.glob('native-si-deploy.*/state.json')):
        old_state = json.loads(path.read_text())
        if (old_state.get('kind') != SESSION_KIND or old_state.get('phase') != 'superseded'
                or old_state.get('remote_install_cleanup') == 'complete'):
            continue
        previous, old_state, old_bundle = load(path.parent)
        if single.is_single(old_bundle):
            cleanup_installed(previous, old_state, old_bundle)


def stale_remote(current):
    """Remote session directories to reclaim: (session, state, whole, path)."""
    states = []
    for path in sorted(current.resolve().parent.glob('native-si-deploy.*/state.json')):
        state = json.loads(path.read_text())
        if state.get('kind') == SESSION_KIND:
            states.append((path.parent.resolve(), state, path.stat().st_mtime))
    # The newest verified install/restore proof makes older interrupted
    # attempts obsolete: recovery always uploads the complete local bundle.
    proofs = [Path(state['readback']).stat().st_mtime for _, state, _ in states
              if state.get('readback') and Path(state['readback']).is_dir()]
    newest = max(proofs, default=None)
    rows = []
    for session, state, changed in states:
        if session == current.resolve() or state.get('remote_reclaim') == 'complete':
            continue
        phase = state['phase']
        if phase == 'restored' and state.get('remote_cleanup') == 'complete':
            continue
        whole = (phase in ('superseded', 'restored') or
                 (phase in ('prepared', 'install_started', 'restore_started') and
                  newest is not None and changed < newest))
        if whole or (phase == 'installed' and state.get('remote_captures') != 'complete'):
            remote = '/mnt/app/root/hooks/native-si-%s-%s' % (state['token'], state['session_id'])
            rows.append((session, state, whole, remote))
    return rows


def reclaim_stale(current):
    """Remove old session directories and historical captures from /mnt/app."""
    rows = stale_remote(current)
    if not rows:
        return
    idle = ' && '.join('[ ! -e {0} ] && [ ! -L {0} ]'.format(path) for path in INSTALL_LOCKS)
    # Each path is named explicitly and must hold its own session token;
    # an unknown or foreign directory is left untouched.
    command = ('set -eu; if {idle}; then mount -uw /net/mmx/mnt/app; trap "mount -ur /net/mmx/mnt/app" 0; '
               'owned() {{ [ -d "$1" ] && [ ! -L "$1" ] && [ -f "$1/transaction-token" ] && '
               '[ ! -L "$1/transaction-token" ] && [ "$(cat "$1/transaction-token")" = "$2" ]; }}; '
               'whole() {{ if owned "$1" "$2"; then rm -rf "$1"; [ ! -e "$1" ]; fi; }}; '
               'captures() {{ if owned "$1" "$2"; then rm -f "$1"/capture.*; fi; }}; ').format(idle=idle)
    for _, state, whole, remote in rows:
        command += '%s %s %s; ' % ('whole' if whole else 'captures', shlex.quote(remote),
                                   shlex.quote(state['token']))
    command += 'echo RECLAIMED; else echo "Install lock present; stale session cleanup skipped"; exit 3; fi'
    print('Reclaiming %d stale session director%s on /mnt/app' % (len(rows), 'y' if len(rows) == 1 else 'ies'),
          flush=True)
    try:
        run('ssh', 'mmi', command)
    except RuntimeError as exc:
        print('Stale session cleanup not completed; continuing: ' + str(exc), flush=True)
        return
    for session, state, whole, _ in rows:
        state['remote_reclaim' if whole else 'remote_captures'] = 'complete'
        save(session, state)


def replace(action, session, state, bundle):
    if action == 'restore' and state['phase'] == 'restored':
        cleanup_restored(session, state, bundle)
        print('Restore already verified; local session retained: ' + str(session))
        return
    state['phase'] = action + '_started'
    save(session, state)  # Persist before the first remote operation, including ambiguous failure.
    print('Session: ' + str(session), flush=True)
    upload(bundle, action)
    q = shlex.quote(remote_path(bundle))
    command = 'set -eu; test ! -L {q}; chmod 755 {q}/si_loader_launcher {q}/install_native_wireless.sh; '.format(q=q)
    resume = ''
    if action == 'restore':
        # Resume only this bundle's two retained locks; never remove foreign locks.
        command += 'resume=; if [ -f /tmp/carplay_video_auto.install-lock ] && [ -f /mnt/app/eso/bin/apps/btstack.loader-lock ] && '
        command += '[ "$(cat /tmp/carplay_video_auto.install-lock)" = {t} ] && [ "$(cat /mnt/app/eso/bin/apps/btstack.loader-lock)" = {t} ]; then resume=--resume; fi; '.format(t=shlex.quote(state['token']))
        resume = ' $resume'
    # Discard only staging verification copies, never originals or captures.
    # This also prevents old install readbacks joining a retained-session restore.
    command += 'rm -f {q}/readback.*; sh {q}/install_native_wireless.sh {action}{resume}'.format(q=q, action=action, resume=resume)
    run('ssh', 'mmi', command)
    state['readback'] = readback(session, bundle, action)
    state['phase'] = 'installed' if action == 'install' else 'restored'
    save(session, state)
    supersede_previous(session, state)
    if action == 'restore':
        cleanup_restored(session, state, bundle)
    else:
        cleanup_installed(session, state, bundle)
        cleanup_superseded(session)
    print('Verified %s. Restart MMI normally with USB disconnected. HU validation still required.' % action)
    print('Session: ' + str(session))


def manager_fallback_capture_command(destination):
    target = shlex.quote(destination)
    # PID files are exclusive, boot-local diagnostics. Keep collection in the
    # same recursive readback as the other logs; never follow symlinks.
    return ('rm -f {target}; (umask 077; set -C; : > {target}); '
            'for manager_log in /tmp/carplay-manager.log.[0-9]*; do '
            'if [ -f "$manager_log" ] && [ ! -L "$manager_log" ]; then '
            'echo "MANAGER_LOG ${{manager_log##*/}}" >> {target}; '
            'cat "$manager_log" >> {target}; fi; done; ').format(target=target)


def system_capture_command(destination):
    output = shlex.quote(str(destination))
    # Process snapshot only. The full slog (sloginfo) was ~1.3 MB of firmware
    # camera/ISO/VPE noise per collection and is no longer captured.
    # Recreate only our staging capture, with noclobber protection against races.
    return ('rm -f {output}; (umask 077; set -C; {{ '
            'echo NATIVE_SYSTEM_BEGIN; '
            'if date; then echo DATE_OK; else echo DATE_FAILED status=$?; fi; '
            'echo NATIVE_PROCESSES_BEGIN; '
            'if pidin ar; then echo PIDIN_OK; else echo PIDIN_FAILED status=$?; fi; '
            'echo NATIVE_SYSTEM_END; '
            '}} > {output} 2>&1); ').format(output=output)


COLLECT_MARK = 'COLLECT_LOG '


def collect_prefix(state):
    # Generated captures have no stored file of their own: they are written as
    # boot-local /tmp files (SCP cannot create directories there, files are fine).
    return '/tmp/wcp-collect.' + state['token'] + '.capture.'


def collect(session, state, bundle):
    if state['phase'] in ('installed', 'superseded'):
        cleanup_installed(session, state, bundle)
        cleanup_superseded(session)
    reclaim_stale(session)
    q = shlex.quote(remote_path(bundle))
    prefix = collect_prefix(state)
    generated = (SYSTEM_LOG, MANAGER_FALLBACK_LOG)
    # Never write captures to /mnt/app. Stored logs are read where they are;
    # the HU reports which of them exist as regular files.
    command = 'set -eu; test -d {q}; test ! -L {q}; [ "$(cat {q}/transaction-token)" = {t} ]; '.format(q=q, t=shlex.quote(state['token']))
    command += 'rm -f {s}*; '.format(s=shlex.quote(prefix))
    for name in LOGS:
        command += 'if [ -f /tmp/{n} ] && [ ! -L /tmp/{n} ]; then echo "{m}{n}"; else echo "Missing log: {n}" >&2; fi; '.format(n=name, m=COLLECT_MARK)
    command += manager_fallback_capture_command(prefix + MANAGER_FALLBACK_LOG)
    command += system_capture_command(prefix + SYSTEM_LOG)
    code, output = transport_capture(['ssh', 'mmi', command])
    if code:
        raise RuntimeError('ssh failed (%s); completion may be unknown. Session retained; no automatic retry.' % code)
    present = []
    for line in (output or '').splitlines():
        if line.startswith(COLLECT_MARK):
            name = line[len(COLLECT_MARK):]
            if name not in LOGS or name in present:
                raise ValueError('Unexpected log report: ' + line)
            present.append(name)
        elif line:
            print(line, flush=True)
    sources = ['/tmp/' + name for name in present] + [prefix + name for name in generated]
    destination = session / ('readback-collect.' + secrets.token_hex(8))
    destination.mkdir(mode=0o700)
    # One legacy SCP connection; the remote side expands the path list.
    run('scp', '-r', 'mmi:' + ' '.join(sources), str(destination))
    local_prefix = prefix[len('/tmp/'):]
    expected = {name: 'capture.' + name for name in present}
    expected.update({local_prefix + name: 'capture.' + name for name in generated})
    captures = list(destination.iterdir())
    if not captures:
        raise ValueError('No diagnostic logs received; collection directory retained: ' + str(destination))
    for path in captures:
        if path.name not in expected or path.is_symlink() or not path.is_file():
            raise ValueError('Unexpected diagnostic capture: ' + str(path))
    for path in captures:
        path.rename(destination / expected[path.name])
    state['capture'] = str(destination)
    save(session, state)
    print('Private logs: ' + state['capture'])
    try:
        run('ssh', 'mmi', 'rm -f {s}*'.format(s=shlex.quote(prefix)))
    except RuntimeError as exc:
        print('Logs saved; /tmp capture removal failed (cleared on reboot): ' + str(exc), flush=True)


def main(args=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action', choices=('install', 'collect', 'restore'))
    group = parser.add_mutually_exclusive_group()
    group.add_argument('--session', type=Path)
    group.add_argument('--auto-session', action='store_true')
    args = parser.parse_args(args)
    # Explicit legacy sessions retain their original whole-file recovery path.
    if args.session and args.action != 'install':
        path = args.session.resolve()
        state = json.loads((path / 'state.json').read_text())
        if state.get('kind') != SESSION_KIND and path.name.startswith(('wireless-receiver.', 'bt-loader-probe.')):
            return subprocess.run([sys.executable, str(ROOT / 'scripts/wireless_receiver_probe.py'),
                                   args.action, '--session', str(path)]).returncode
    if args.action == 'install':
        if args.session or args.auto_session:
            parser.error('Install creates a fresh retained session')
        session, state, bundle = prepare_install(ROOT)
        replace('install', session, state, bundle)
    else:
        session, state, bundle = select(args.session)
        if args.action == 'collect':
            collect(session, state, bundle)
        else:
            replace('restore', session, state, bundle)
    return 0


if __name__ == '__main__':
    try:
        raise SystemExit(main())
    except (OSError, ValueError, RuntimeError) as exc:
        print('STOP: ' + str(exc), file=sys.stderr)
        raise SystemExit(1)
