#!/usr/bin/env python3
"""Compare explicit anchor/yaw/XML-position camera construction to saved ARM.

This does not select maneuver classes, anchors, heading or fitting point sets.
"""
import argparse
import json
from pathlib import Path
import subprocess
import sys
import xml.etree.ElementTree as ET
ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from tools.firmware.emulate_p5092_kdk_camera_anchor import build
from tools.firmware.emulate_p5092_kdk_input import PATHFINDER_SHA256
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.maneuver.verify_stock_kdk_camera import settings


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('pathfinder', type=Path)
    parser.add_argument('resources', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=False)
    binary = args.output.resolve() / 'anchor'
    subprocess.run(['cc', '-std=c99', '-Wall', '-Wextra', '-Werror', '-ffp-contract=off',
                    '-fsanitize=address,undefined', '-g',
                    str(ROOT / 'tools/maneuver/build_stock_camera_anchor.c'),
                    str(ROOT / 'tools/maneuver/research/stock_camera_anchor.c'),
                    str(ROOT / 'src/maneuver_render/stock_kdk_camera.c'),
                    str(ROOT / 'src/maneuver_render/stock_resources.c'), '-lm', '-o', str(binary)], check=True)
    elf = SavedELF(args.pathfinder, PATHFINDER_SHA256)
    xml = (args.resources / 'kdk.xml').read_bytes()
    report = []
    profiles = [('center', (.5, .5), 1, (328, 181)),
                ('offset', (.6, .4), 1, (328, 181)),
                ('zoom', (.36, .64), .7, (328, 181)),
                ('small', (.58, .46), 1.5, (210, 153)),
                ('asymmetric', (.63, .37), 1, (328, 181))]
    for name, position, scale, (width, height) in profiles:
        tree = ET.fromstring(xml)
        elements = {e.attrib.get('name'): e for e in tree}
        elements['SingleManeuverPosition'].attrib['value'] = ' '.join(map(str, position))
        elements['CameraScale'].attrib['value'] = str(scale)
        if name == 'asymmetric':
            elements['CameraPosition'].attrib.update(x='35', y='-240', z='170')
            elements['CameraTarget'].attrib.update(x='12', y='30', z='-7')
            elements['CameraAngle'].attrib['value'] = '54'
        folder = args.output / name
        folder.mkdir()
        payload = ET.tostring(tree)
        (folder / 'kdk.xml').write_bytes(payload)
        cfg = settings(payload)
        for anchor in ((0, 0, 0), (37, -22, 0), (-120, 85, 5)):
            for yaw in (0, .4, -1.1, 2.8):
                native = build(elf, cfg, width, height, anchor, yaw, scale, position)
                source = '%d %d %s %s\n' % (width, height, ' '.join(map(str, anchor)), yaw)
                actual = json.loads(subprocess.check_output([str(binary), str(folder.resolve()),
                                     'SingleManeuverPosition'], input=source.encode()))
                errors = {key: max(abs(a-b) for a, b in zip(actual[key], native[key]))
                          for key in ('eye', 'target', 'view', 'projection')}
                if max(errors.values()) > .01 or abs(actual['scale']-native['scale']) > 1e-6:
                    raise ValueError('%s %s %s differs: %s C=%s ARM=%s' % (name, anchor, yaw, errors, actual, native))
                report.append(dict(profile=name, anchor=anchor, yaw=yaw, errors=errors, c=actual, native=native))
    missing = args.output / 'missing-position'
    missing.mkdir()
    tree = ET.fromstring(xml)
    for e in list(tree):
        if e.attrib.get('name') == 'SingleManeuverPosition':
            tree.remove(e)
    (missing / 'kdk.xml').write_bytes(ET.tostring(tree))
    rejection = subprocess.run([str(binary), str(missing.resolve()), 'SingleManeuverPosition'],
                               input=b'328 181 0 0 0 0\n', stdout=subprocess.PIPE, check=False)
    assert rejection.returncode == 2 and not rejection.stdout
    result = dict(missing_position_rejected=True, cases=len(report), maximum_error=max(max(r['errors'].values()) for r in report),
                  scope=__doc__, results=report)
    (args.output / 'verification.json').write_text(json.dumps(result, indent=2) + '\n')
    print(json.dumps({k:v for k,v in result.items() if k!='results'}, indent=2))


if __name__ == '__main__':
    main()
