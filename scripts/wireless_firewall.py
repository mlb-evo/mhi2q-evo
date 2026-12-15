"""Reviewed P5092 PF profiles: the WCP rule block follows the port definitions."""
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[1]
PORTS = ROOT / 'src/carplay_manager/wlan/ports.h'
CONFIG_DIR = ROOT / 'deploy/wireless/firewall'
WIRED_PORTS = ROOT / 'src/carplay_manager/usb/airplay/ports.h'
AUDIO_IPC = ROOT / 'src/common/wireless_audio/audio_ipc.h'
PROFILES = ('pf.conf', 'pf.ecm0.conf', 'pf.mlan0.conf', 'pf.ppp0.conf')
BLOCK = b'block in quick on $wlan_if from any to ($wlan_if)\n'
BEGIN = b'# BEGIN WCP diagnostic listeners (restore after test)\n'
END = b'# END WCP diagnostic listeners\n'


def ports():
    values = dict(re.findall(r'^#define WCP_(CONTROL|EVENT|DATA|TIMING|VIDEO|CLUSTER|AUDIO100_DATA|AUDIO100_CONTROL|AUDIO101_DATA|AUDIO101_CONTROL|AUDIO102_DATA|AUDIO102_CONTROL|AUDIO103_DATA|SETTINGS)_PORT ([0-9]+)$', PORTS.read_text(), re.M))
    if set(values) != {'CONTROL', 'EVENT', 'DATA', 'TIMING', 'VIDEO', 'CLUSTER', 'AUDIO100_DATA', 'AUDIO100_CONTROL', 'AUDIO101_DATA', 'AUDIO101_CONTROL', 'AUDIO102_DATA', 'AUDIO102_CONTROL', 'AUDIO103_DATA', 'SETTINGS'}:
        raise ValueError('Invalid diagnostic port definitions')
    values = {key: int(value) for key, value in values.items()}
    if len(set(values.values())) != 14 or any(not 1024 <= v < 49152 for v in values.values()):
        raise ValueError('Diagnostic ports must be distinct, unprivileged and non-ephemeral')
    return values


def wired_ports():
    values = dict(re.findall(r'^#define CP_WIRED_(EVENT|TIMING|AUDIO_MAIN_DATA|AUDIO_MAIN_CONTROL|AUDIO_ALT_DATA|AUDIO_ALT_CONTROL|AUDIO_BUFFERED_DATA|SETTINGS)_PORT ([0-9]+)u$', WIRED_PORTS.read_text(), re.M))
    if set(values) != {'EVENT', 'TIMING', 'AUDIO_MAIN_DATA', 'AUDIO_MAIN_CONTROL', 'AUDIO_ALT_DATA', 'AUDIO_ALT_CONTROL', 'AUDIO_BUFFERED_DATA', 'SETTINGS'}:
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


def rules():
    """Return the complete WCP block generated from the port definitions."""
    p = ports()
    usb = wired_ports()
    extra = ', ' + ', '.join(map(str, extra_audio_ports()))
    tcp = ', '.join(str(p[k]) for k in ('CONTROL', 'EVENT', 'DATA', 'VIDEO', 'CLUSTER', 'AUDIO103_DATA', 'SETTINGS'))
    udp = ', '.join(str(p[k]) for k in ('TIMING', 'AUDIO100_DATA', 'AUDIO100_CONTROL', 'AUDIO101_DATA',
                                         'AUDIO101_CONTROL', 'AUDIO102_DATA', 'AUDIO102_CONTROL'))
    wired_udp = ', '.join(str(usb[key]) for key in ('AUDIO_MAIN_DATA', 'AUDIO_MAIN_CONTROL',
                                                     'AUDIO_ALT_DATA', 'AUDIO_ALT_CONTROL'))
    return (BEGIN.decode() +
            'pass in quick on $wlan_if inet proto tcp from ($wlan_if:network) to ($wlan_if) '
            'port { ' + tcp + ' } flags S/SA keep state allow-opts\n'
            'pass in quick on $wlan_if inet proto udp from ($wlan_if:network) to ($wlan_if) '
            'port { ' + udp + extra + ' } keep state allow-opts\n'
            '# Wired IPv6 media; discovery/control/event/timing retain stock USB rules.\n'
            'pass in quick on carplay0 inet6 proto tcp from fe80::/10 to fe80::/10 '
            'port { ' + str(p['VIDEO']) + ', ' + str(usb['AUDIO_BUFFERED_DATA']) + ', ' + str(usb['SETTINGS']) +
            ' } flags S/SA keep state allow-opts\n'
            'pass in quick on carplay0 inet6 proto udp from fe80::/10 to fe80::/10 '
            'port { ' + wired_udp + extra + ' } keep state allow-opts\n' +
            END.decode()).encode()


def validate(configured):
    """Require exactly one generated WCP block, directly before the uap0 quick block."""
    block = rules()
    if (configured.count(BEGIN) != 1 or configured.count(END) != 1 or
            configured.count(BLOCK) != 1 or configured.count(block + BLOCK) != 1):
        raise ValueError('PF profile WCP block differs from port definitions')
    return configured


def validate_profiles(directory=CONFIG_DIR):
    for name in PROFILES:
        try:
            validate((directory / name).read_bytes())
        except ValueError as exc:
            raise ValueError(str(exc) + ': ' + name) from None
