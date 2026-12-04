"""Install complete reviewed P5092 PF profiles; reuse repository originals."""
import hashlib
import json
from pathlib import Path
import re
import uuid

from hu_remote import q, read_files

ROOT = Path(__file__).resolve().parents[1]
PORTS = ROOT / 'src/carplay_manager/wlan/ports.h'
CONFIG_DIR = ROOT / 'deploy/wireless/firewall'
WIRED_PORTS = ROOT / 'src/carplay_manager/usb/airplay/ports.h'
AUDIO_IPC = ROOT / 'src/common/wireless_audio/audio_ipc.h'
TARGET = '/net/mmx/mnt/system/etc/pf.conf'
PFCTL = '/mnt/app/armle/sbin/pfctl'
STOCK_SHA = '458118519fcb1880b24ffb6fcd777203f5d750ba77fdfb6cccdce80cc3401581'
PROFILES = {
    'pf.conf': STOCK_SHA,
    'pf.ecm0.conf': '0ab7f6621c2a2fa77c6060c6245f4c64b76b0396d80b634bcd6ca93b7bd780ff',
    'pf.mlan0.conf': '318ac6727b9de6c61f1ec70e7360f52b21d4ec41b2c82a34ebb8993874b35bb8',
    'pf.ppp0.conf': 'c539296e8c3853065dd6b0c71b32d3149860252d51c1ac66e13591031f5a5c9a',
}
BLOCK = b'block in quick on $wlan_if from any to ($wlan_if)\n'
PLAN = 'firewall-state.json'


def sha(data):
    return hashlib.sha256(data).hexdigest()


def ports():
    values = dict(re.findall(r'^#define WCP_(CONTROL|EVENT|DATA|TIMING|VIDEO|CLUSTER|AUDIO100_DATA|AUDIO100_CONTROL|AUDIO101_DATA|AUDIO101_CONTROL|AUDIO102_DATA|AUDIO102_CONTROL|AUDIO103_DATA)_PORT ([0-9]+)$', PORTS.read_text(), re.M))
    if set(values) != {'CONTROL', 'EVENT', 'DATA', 'TIMING', 'VIDEO', 'CLUSTER', 'AUDIO100_DATA', 'AUDIO100_CONTROL', 'AUDIO101_DATA', 'AUDIO101_CONTROL', 'AUDIO102_DATA', 'AUDIO102_CONTROL', 'AUDIO103_DATA'}:
        raise ValueError('Invalid diagnostic port definitions')
    values = {key: int(value) for key, value in values.items()}
    if len(set(values.values())) != 13 or any(not 1024 <= v < 49152 for v in values.values()):
        raise ValueError('Diagnostic ports must be distinct, unprivileged and non-ephemeral')
    return values


def wired_ports():
    values = dict(re.findall(r'^#define CP_WIRED_(EVENT|TIMING|AUDIO_MAIN_DATA|AUDIO_MAIN_CONTROL|AUDIO_ALT_DATA|AUDIO_ALT_CONTROL|AUDIO_BUFFERED_DATA)_PORT ([0-9]+)u$', WIRED_PORTS.read_text(), re.M))
    if set(values) != {'EVENT', 'TIMING', 'AUDIO_MAIN_DATA', 'AUDIO_MAIN_CONTROL', 'AUDIO_ALT_DATA', 'AUDIO_ALT_CONTROL', 'AUDIO_BUFFERED_DATA'}:
        raise ValueError('Invalid wired endpoint port definitions')
    values = {key: int(value) for key, value in values.items()}
    if len(set(values.values())) != len(values) or any(not 1024 <= value < 49152 for value in values.values()):
        raise ValueError('Invalid wired endpoint port policy')
    return values


def extra_audio_ports():
    text = AUDIO_IPC.read_text()
    first = int(re.search(r'^#define WAI_EXTRA_DATA_PORT ([0-9]+)u$', text, re.M)[1])
    lanes = int(re.search(r'WAI_LANES = ([0-9]+)', text)[1])
    extra = 3  # WAI_EXTRA, following the three original tuples
    stride = int(re.search(r'^#define WAI_PORT_STRIDE ([0-9]+)u$', text, re.M)[1])
    return list(range(first, first + (lanes - extra) * stride))


def patch_config(original, expected_sha=None):
    # Exact reviewed firmware only: do not silently adapt a foreign firewall.
    if sha(original) != (expected_sha or STOCK_SHA) or original.count(BLOCK) != 1:
        raise ValueError('Unsupported/modified pf.conf; preserve it for offline review')
    p = ports()
    usb = wired_ports()
    tcp = ', '.join(str(p[k]) for k in ('CONTROL', 'EVENT', 'DATA', 'VIDEO', 'CLUSTER', 'AUDIO103_DATA'))
    rules = ('# BEGIN WCP diagnostic listeners (restore after test)\n'
             'pass in quick on $wlan_if inet proto tcp from ($wlan_if:network) to ($wlan_if) '
             'port { '+tcp+' } flags S/SA keep state allow-opts\n'
             'pass in quick on $wlan_if inet proto udp from ($wlan_if:network) to ($wlan_if) '
             'port { '+', '.join(str(p[k]) for k in ('TIMING', 'AUDIO100_DATA', 'AUDIO100_CONTROL', 'AUDIO101_DATA', 'AUDIO101_CONTROL', 'AUDIO102_DATA', 'AUDIO102_CONTROL'))+(', '+', '.join(map(str, extra_audio_ports())))+' } keep state allow-opts\n'
             '# Wired IPv6 media; discovery/control/event/timing retain stock USB rules.\n'
             'pass in quick on carplay0 inet6 proto tcp from fe80::/10 to fe80::/10 '
             'port { '+str(p['VIDEO'])+', '+str(usb['AUDIO_BUFFERED_DATA'])+' } flags S/SA keep state allow-opts\n'
             'pass in quick on carplay0 inet6 proto udp from fe80::/10 to fe80::/10 '
             'port { '+', '.join(str(usb[key]) for key in ('AUDIO_MAIN_DATA', 'AUDIO_MAIN_CONTROL', 'AUDIO_ALT_DATA', 'AUDIO_ALT_CONTROL'))+(', '+', '.join(map(str, extra_audio_ports())))+' } keep state allow-opts\n'
             '# END WCP diagnostic listeners\n').encode()
    return original.replace(BLOCK, rules + BLOCK)


def save(folder, state):
    tmp = folder / (PLAN + '.new')
    tmp.write_text(json.dumps(state, indent=2) + '\n')
    tmp.replace(folder / PLAN)


def standard_profiles():
    """Return reviewed stock/standard bytes; never derive rules from live edits."""
    result = {}
    for name, expected in PROFILES.items():
        configured = (CONFIG_DIR / name).read_bytes()
        begin = b'# BEGIN WCP diagnostic listeners (restore after test)\n'
        end = b'# END WCP diagnostic listeners\n'
        if configured.count(begin) != 1 or configured.count(end) != 1:
            raise ValueError('Invalid standard PF block: ' + name)
        first = configured.index(begin)
        last = configured.index(end, first) + len(end)
        original = (CONFIG_DIR / (name + '.original')).read_bytes()
        if (configured[:first] + configured[last:] != original or
                patch_config(original, expected) != configured):
            raise ValueError('Standard PF policy differs from port definitions: ' + name)
        result[name] = (original, configured)
    return result


def prepare(remote, folder):
    """Replace full boot profiles; rollback uses the repository's stock originals.

    Never download or preserve the previously installed policy. Only staged and
    newly installed bytes are read back for verification. Bluetooth restore
    leaves these persistent standard profiles installed.
    """
    profiles = standard_profiles()
    paths = {name: str(Path(TARGET).parent / name) for name in profiles}
    lock = '/tmp/carplay_video_auto.install-lock'
    token = uuid.uuid4().hex
    staged = {name: path + '.wcp-new.' + token for name, path in paths.items()}
    rollback_staged = {name: path + '.wcp-restore.' + token for name, path in paths.items()}
    guard = ('test -f {0}; test ! -L {0}; test "$(cat {0})" = {1}; '.format(q(lock), q(token)))
    for name, path in paths.items():
        print('PF: ' + str(CONFIG_DIR / name) + ' -> ' + path +
              ' (полная замена; оригинал: ' + str(CONFIG_DIR / (name + '.original')) + ')', flush=True)
    state = {'version': 5, 'phase': 'preparing', 'profiles': list(profiles),
             'sources': str(CONFIG_DIR), 'rollback': 'repository-originals', 'sha256': {
                 name: sha(data[1]) for name, data in profiles.items()}}
    save(folder, state)
    # Do not remove someone else's lock if acquisition fails.
    remote.run('test -x ' + q(PFCTL) + '; '
               'test ! -e /mnt/app/eso/bin/apps/btstack.loader-lock; '
               'test ! -L /mnt/app/eso/bin/apps/btstack.loader-lock; '
               '(set -C; echo ' + q(token) + ' > ' + q(lock) + ')')
    mounted = False
    replacing = False
    completed = False

    def upload_verified(path, data):
        remote.run(guard + '(set -C; cat > ' + q(path) + ')', data)
        if read_files(remote, [path], prefix=guard.rstrip('; '))[path] != data:
            raise ValueError('PF staged-byte verification failed: ' + path)

    try:
        remote.run(guard + 'mount -uw /net/mmx/mnt/system')
        mounted = True
        for name, path in paths.items():
            upload_verified(staged[name], profiles[name][1])
        commands = []
        for name, path in paths.items():
            commands.extend([
                q(PFCTL) + ' -n -R -f ' + q(staged[name]),
                'chmod 644 ' + q(staged[name]),
                'test ! -L ' + q(path),
                'test -f ' + q(path)])
        remote.run(guard + '; '.join(commands))
        verified = read_files(remote, staged.values(), prefix=guard.rstrip('; '))
        if any(verified[staged[name]] != profiles[name][1] for name in paths):
            raise ValueError('PF stage changed before replacement')
        state['phase'] = 'installing'
        save(folder, state)
        replacing = True
        remote.run(guard + '; '.join('mv -f ' + q(staged[name]) + ' ' + q(path)
                             for name, path in paths.items()) + '; sync')
        installed = read_files(remote, paths.values(), prefix=guard.rstrip('; '))
        if any(installed[path] != profiles[name][1] for name, path in paths.items()):
            raise ValueError('PF installed-byte verification failed')
        state['phase'] = 'standard'
        save(folder, state)
        completed = True
    except Exception:
        if replacing:
            state['phase'] = 'rollback-failed'
            save(folder, state)
            for name in paths:
                upload_verified(rollback_staged[name], profiles[name][0])
            remote.run(guard + '; '.join(
                'chmod 644 ' + q(rollback_staged[name]) + '; mv -f ' +
                q(rollback_staged[name]) + ' ' + q(path) for name, path in paths.items()) + '; sync')
            restored = read_files(remote, paths.values(), prefix=guard.rstrip('; '))
            if any(restored[path] != profiles[name][0] for name, path in paths.items()):
                raise ValueError('PF repository-original rollback verification failed: ' + token)
        state['phase'] = 'rolled-back' if replacing else 'failed'
        save(folder, state)
        raise
    finally:
        # If rollback itself failed, retain transaction files and the owned lock.
        if not replacing or completed or state['phase'] == 'rolled-back':
            cleanup = guard + 'rm -f ' + ' '.join(q(p) for p in list(staged.values()) + list(rollback_staged.values()))
            if mounted:
                cleanup += '; mount -ur /net/mmx/mnt/system'
            cleanup += '; rm -f ' + q(lock)
            remote.run(cleanup)
        elif mounted:
            remote.run(guard + 'mount -ur /net/mmx/mnt/system')
