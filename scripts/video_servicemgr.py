"""Check the reviewed dsistartup.json video startup command; local files only."""
import json
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[1]
CONFIG = 'dsistartup.json'
REVIEWED = 'deploy/servicemgr/' + CONFIG
SUPERVISOR = '/mnt/app/root/hooks/carplay_video_supervisor.sh'
# The only project change to the factory file: one detached normal-startup
# command, appended last, that runs the supervisor.
STARTUP_LIST = 'on_startup_normal'
STARTUP_COMMAND = 'system-call'


def load(path):
    return json.loads(re.sub(r'^\s*#.*$', '', path.read_text(), flags=re.M))


def references(value):
    """Every command anywhere in the file that mentions the supervisor."""
    if isinstance(value, dict):
        if SUPERVISOR in value.get('commandline', ''):
            yield value
        for item in value.values():
            yield from references(item)
    elif isinstance(value, list):
        for item in value:
            yield from references(item)


def validate(reviewed):
    """The supervisor runs from exactly one command, the last of on_startup_normal."""
    value = load(reviewed)
    normal = value.get(STARTUP_LIST)
    if not isinstance(normal, list) or not normal:
        raise ValueError('Expected a non-empty %s command array' % STARTUP_LIST)
    command = normal[-1]
    if (not isinstance(command, dict) or command.get('cmd') != STARTUP_COMMAND or
            not command.get('commandline', '').startswith('/bin/sh ' + SUPERVISOR + ' ')):
        raise ValueError('Last %s command must run %s' % (STARTUP_LIST, SUPERVISOR))
    if len(list(references(value))) != 1:
        raise ValueError('dsistartup.json must start the supervisor exactly once')
    return reviewed
