#!/usr/bin/env python3
"""Prepare original P5092 resources for the renderer's read-only resource API.

Uses saved navigation files only. Payloads and XML are copied byte-for-byte;
CFF member names become case-folded relative paths matching native lookup.
"""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.extract_p5092_guidance_resources import read_cff, safe_name
from tools.firmware.inspect_p5092_stock_rgi import geometry_profile
from tools.firmware.inspect_p5092_kdk_material import decode_material

REGION = Path('resources/app/au/eu')
ARCHIVES = ((REGION / 'images.cff', 'images'),
            (REGION / 'textures/textures.cff', 'textures'),
            (REGION / 'Models/objects.cff', 'models'),
            (REGION / 'guidanceview/guidanceviewcommon_328x181.cff', 'guidance'))
KDX = REGION / 'intersectionmap/KDKConfig_328x181.kdx'
MATERIAL_ARCHIVE = Path('Materials/materials.cff')
MATERIAL_NAMES = ('ColorSpecular.mtlbin', 'ColorFadeoutLighting.mtlbin')


def digest(data):
    return hashlib.sha256(data).hexdigest()


def prepare(navigation, output):
    if output.exists():
        raise FileExistsError(output)
    profile_bytes = (navigation / KDX).read_bytes()
    profile = geometry_profile(profile_bytes, str(KDX))
    entries = {'kdk.xml': (profile_bytes, str(KDX), None)}
    sources = {}
    for relative, prefix in (*ARCHIVES, (MATERIAL_ARCHIVE, 'materials')):
        data = (navigation / relative).read_bytes()
        members = read_cff(data)
        sources[str(relative)] = {'sha256': digest(data), 'members': len(members)}
        for member in members:
            if relative == MATERIAL_ARCHIVE and member['name'] not in MATERIAL_NAMES:
                continue
            path = prefix + '/' + safe_name(member['name']).as_posix().lower()
            if any(ord(c) < 32 or ord(c) >= 127 or c == ':' for c in path):
                raise ValueError('Unsupported resource path: ' + path)
            if path in entries:
                raise ValueError('Resource path collision: ' + path)
            payload = data[member['offset']:member['offset'] + member['size']]
            if relative == MATERIAL_ARCHIVE:
                decode_material(payload)  # Validate; retain the original encoded material.
            entries[path] = (payload, str(relative), member['name'])
    for name in MATERIAL_NAMES:
        if 'materials/' + name.lower() not in entries:
            raise ValueError('Missing original material: ' + name)
    output.mkdir(parents=True)
    try:
        manifest = {'profile_sha256': digest(profile_bytes), 'active_settings': len(profile['settings']),
                    'archives': sources, 'resources': [],
                    'scope': 'Original payloads; no GPU material/PVR/SFC execution and no deployment.'}
        for name, (data, source, member) in sorted(entries.items()):
            target = output / name
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(data)
            manifest['resources'].append({'path': name, 'source': source, 'member': member,
                                          'bytes': len(data), 'sha256': digest(data)})
        (output / 'manifest.json').write_text(json.dumps(manifest, indent=2) + '\n')
        # Verify every prepared payload, including the complete original XML.
        for entry in manifest['resources']:
            if digest((output / entry['path']).read_bytes()) != entry['sha256']:
                raise ValueError('Prepared payload verification failed')
        return manifest
    except BaseException:
        shutil.rmtree(output)
        raise


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('navigation', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    report = prepare(args.navigation, args.output)
    print(len(report['resources']), 'original resources;', report['active_settings'], 'active KDX settings')


if __name__ == '__main__':
    main()
