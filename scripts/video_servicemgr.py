"""Validate complete P5092 configs for detached dsistartup video startup."""
import json
from pathlib import Path
import re

DIRECTORY = Path(__file__).resolve().parents[1] / 'deploy/servicemgr'
REPLACEMENT_DIRECTORY = DIRECTORY.parent
CONFIG_NAMES = ('dsistartup.json',)
# Completed P5092 marker experiment (2026-10-01), POSIX cksum and byte size.
MARKER_INPUT_CKSUM = '2120742051 34538'
MARKER_STARTUP = {'cmd': 'system-call',
                  'commandline': 'echo carplay-startup-test-v1 > /tmp/carplay-startup-test.log',
                  'timeout': 10000, 'blocking': False}


def load(path):
    return json.loads(re.sub(r'^\s*#.*$', '', path.read_text(), flags=re.M))


def replacement_configs(baseline):
    """Validate complete deploy files; return their exact bytes without rewriting."""
    replacements = {name: (REPLACEMENT_DIRECTORY/name).read_bytes() for name in CONFIG_NAMES}
    current = {name: load(REPLACEMENT_DIRECTORY/name) for name in CONFIG_NAMES}
    validated = {name: load_bytes(data) for name, data in patched_configs(REPLACEMENT_DIRECTORY).items()}
    if current != validated:
        raise ValueError('Complete deploy configurations must already contain the dsistartup launcher')
    expected = {name: load_bytes(data) for name, data in patched_configs(baseline).items()}
    if current != expected:
        raise ValueError('Target snapshot differs from complete deploy configurations; review full files locally')
    return replacements


def patched_configs(directory):
    startup = load(DIRECTORY/'startup.json')
    # Exact retired procstart commands remain accepted migration inputs.
    name = 'carplay_video_service'
    legacy_name = 'carplay_video_supervisor'
    previous_startup = {'cmd': 'procstart', 'app': name,
                        'timeout': 10000, 'blocking': False}
    legacy_startup = {**previous_startup, 'app': legacy_name}
    dsi = load(directory/'dsistartup.json')
    normal = dsi['on_startup_normal']
    if not isinstance(normal, list):
        raise ValueError('Expected on_startup_normal command array')
    def references(value):
        if isinstance(value, dict):
            if (value.get('app') in (name, legacy_name) or
                    value.get('commandline') == 'echo carplay-startup-test-v1 > /tmp/carplay-startup-test.log' or
                    'carplay_video_' in value.get('commandline', '')):
                yield value
            for v in value.values():
                yield from references(v)
        elif isinstance(value, list):
            for v in value:
                yield from references(v)
    refs = list(references(dsi))
    if refs:
        if (len(refs) != 1 or refs[0] not in normal or
                refs[0] not in (startup, previous_startup, legacy_startup, MARKER_STARTUP)):
            raise ValueError('Conflicting or non-normal video startup command')
        normal[normal.index(refs[0])] = startup.copy()
    else:
        normal.append(startup)
    return {'dsistartup.json': (json.dumps(dsi, indent=4)+'\n').encode()}


def load_bytes(data):
    return json.loads(re.sub(r'^\s*#.*$', '', data.decode(), flags=re.M))
