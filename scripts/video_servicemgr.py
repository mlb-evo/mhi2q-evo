"""Check the reviewed dsistartup.json against the factory file; local files only."""
import json
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[1]
CONFIG = 'dsistartup.json'
REVIEWED = 'deploy/servicemgr/' + CONFIG
FACTORY = 'deploy/native_wireless/factory/' + CONFIG
SUPERVISOR = '/mnt/app/root/hooks/carplay_video_supervisor.sh'
# The only change: one detached normal-startup command that runs the supervisor.
STARTUP_LIST = 'on_startup_normal'
STARTUP_COMMAND = 'system-call'


def load(path):
    return json.loads(re.sub(r'^\s*#.*$', '', path.read_text(), flags=re.M))


def validate(reviewed, factory):
    """reviewed must be factory with the supervisor command appended to on_startup_normal."""
    value = load(reviewed)
    expected = load(factory)
    normal = value.get(STARTUP_LIST)
    if not isinstance(normal, list) or not normal:
        raise ValueError('Expected a non-empty %s command array' % STARTUP_LIST)
    command = normal[-1]
    expected[STARTUP_LIST].append(command)
    if value != expected:
        raise ValueError('dsistartup.json may only append the supervisor command to ' + STARTUP_LIST)
    if (not isinstance(command, dict) or command.get('cmd') != STARTUP_COMMAND or
            not command.get('commandline', '').startswith('/bin/sh ' + SUPERVISOR + ' ')):
        raise ValueError('Appended dsistartup command must run ' + SUPERVISOR)
    return reviewed
