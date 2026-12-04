#!/usr/bin/env python3
"""Shared manager build/configuration validation for the native SI package."""
import hashlib
import json
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[1]
EXECUTABLES = ('carplay_manager', 'identity_provider', 'mfi_auth_helper')
CONFIG = 'smartphone_integrator.json'
CAPTURE_SHA256 = '9b6a1c6ba99e8bc9fd01ed01b1141c75772f1544f0f9a01c2e58d93a23a09855'
CONFIG_TARGET = '/mnt/system/etc/eso/production/' + CONFIG
HOOKS = '/mnt/app/root/hooks/'


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def require(value, message):
    if not value:
        raise ValueError(message)


def load_config(path):
    return json.loads(re.sub(r'^\s*#.*$', '', path.read_text(), flags=re.M))


def validate_config(directory):
    original = directory / (CONFIG + '.original')
    require(digest(original) == CAPTURE_SHA256, 'Captured SI configuration changed')
    before = load_config(original)
    after = load_config(directory / CONFIG)
    expected = load_config(original)
    child = expected['children']['carplay']
    child['exec'] = 'carplay_manager'
    child['cleanupScript'] = ''
    require(after == expected, 'Only CarPlay executable and cleanupScript may change')
    require(before['children']['carplay']['path'] == HOOKS.rstrip('/'),
            'Captured child path mismatch')
    require(after['children']['carplay']['params'] == '', 'SI child must have no arguments')
    require(not any(value.startswith('LD_PRELOAD=')
                    for value in after['children']['carplay']['envs']), 'Preload is forbidden')


def validate_artifacts(root):
    directory = root / 'build/carplay-manager'
    manifest = json.loads((directory / 'manifest.json').read_text())
    require(bool(manifest.get('sources')), 'Recompile development target: source hashes missing')
    for name, expected in manifest['sources'].items():
        path = Path(name)
        require(not path.is_absolute() and '..' not in path.parts, 'Invalid source path')
        require(digest(root / path) == expected, 'Source changed since compilation: ' + name)
    for name in EXECUTABLES:
        path = directory / name
        require(digest(path) == manifest[name], 'Executable hash mismatch: ' + name)
        data = path.read_bytes()
        require(len(data) >= 20 and data[:6] == b'\x7fELF\x01\x01'
                and data[18:20] == b'\x28\x00', 'Expected ARM32 little-endian ELF: ' + name)
    return directory



if __name__ == '__main__':
    raise SystemExit('Standalone USB packages are retired; use scripts/build_native_wireless.py')
