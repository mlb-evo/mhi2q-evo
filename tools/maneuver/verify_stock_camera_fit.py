#!/usr/bin/env python3
"""Compare bounded C scale search to native ARM, using complete XML fixtures.

Explicit fixture boundary/range selection is not a recovered maneuver classifier.
Optional anchor positioning and native point extraction remain outside this test.
"""
import argparse
import json
from pathlib import Path
import subprocess
import sys
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from tools.firmware.emulate_p5092_kdk_camera_fit import fit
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
    binary = args.output.resolve() / 'camera-fit'
    subprocess.run(['cc', '-std=c99', '-Wall', '-Wextra', '-Werror', '-ffp-contract=off',
                    '-fsanitize=address,undefined', '-g',
                    str(ROOT / 'tools/maneuver/build_stock_camera_fit.c'),
                    str(ROOT / 'tools/maneuver/research/stock_camera_scale_fit.c'),
                    str(ROOT / 'tools/maneuver/research/stock_camera_anchor.c'),
                    str(ROOT / 'src/maneuver_render/stock_kdk_camera.c'),
                    str(ROOT / 'src/maneuver_render/stock_resources.c'), '-lm', '-o', str(binary)], check=True)
    elf = SavedELF(args.pathfinder, PATHFINDER_SHA256)
    xml = (args.resources / 'kdk.xml').read_bytes()
    cases = {'empty': [], 'center': [[0, 0, 0]], 'small': [[-10, 0, 0], [10, 0, 0]],
             'wide': [[-100, 0, 0], [100, 0, 0]], 'huge': [[-1000, 0, 0], [1000, 0, 0]],
             'asymmetric': [[-70, 40, 3], [40, 0, 6], [90, 120, 4]],
             'behind': [[0, -1000, 1000]], 'near_plane': [[0, -420, 295]]}
    report = []
    for profile, scale, bounds in (('original', 1, None), ('wide_range', 1, '.1 3'),
                                    ('nonunit_start', .4, '.1 3'),
                                    ('quadrilateral', 1, '.1 3'),
                                    ('small_viewport', 1, '.1 3')):
        tree = ET.fromstring(xml)
        elements = {e.attrib.get('name'): e for e in tree}
        elements['CameraScale'].attrib['value'] = str(scale)
        if bounds is not None:
            elements['ComplexManeuverScaleRange'].attrib['value'] = bounds
        if profile == 'quadrilateral':
            for i, (x, y) in enumerate(((.15, .85), (.81, .73), (.69, .17), (.21, .23))):
                elements['ComplexManeuverBoundary'].attrib.update({'x%d' % i: str(x), 'y%d' % i: str(y)})
        width, height = (210, 153) if profile == 'small_viewport' else (328, 181)
        folder = args.output / profile
        folder.mkdir()
        payload = ET.tostring(tree)
        (folder / 'kdk.xml').write_bytes(payload)
        cfg = settings(payload)
        boundary = elements['ComplexManeuverBoundary']
        polygon = [[float(boundary.attrib['x%d' % i]), float(boundary.attrib['y%d' % i])] for i in range(4)]
        minimum, maximum = map(float, elements['ComplexManeuverScaleRange'].attrib['value'].split())
        for name, points in cases.items():
            for clamp in (False, True):
                native = fit(elf, cfg, width, height, polygon, points, scale, minimum, maximum, scale, clamp)
                source = '%d %d %d %d\n%s\n' % (width, height, len(points), int(clamp),
                                                    '\n'.join(' '.join(map(str, p)) for p in points))
                actual = json.loads(subprocess.check_output([str(binary), str(folder.resolve()),
                                       'ComplexManeuverBoundary', 'ComplexManeuverScaleRange'], input=source.encode()))
                if actual['accepted'] != native['accepted'] or abs(actual['scale'] - native['scale']) > 2e-5:
                    raise ValueError('%s/%s clamp=%s differs: %s vs %s' % (profile, name, clamp, actual, native))
                if len(actual['scales']) != len(native['scales']):
                    raise ValueError('Different search iteration count')
                trace_error = max(abs(a-b) for a, b in zip(actual['scales'], native['scales']))
                if trace_error > 1e-4:
                    raise ValueError('Different search trace: %s' % trace_error)
                report.append(dict(trace_error=trace_error, profile=profile, case=name, clamp=clamp, native=native, c=actual,
                                   absolute_error=abs(actual['scale'] - native['scale'])))
    rejected = []
    for missing in ('ComplexManeuverBoundary', 'ComplexManeuverScaleRange'):
        tree = ET.fromstring(xml)
        for e in list(tree):
            if e.attrib.get('name') == missing:
                tree.remove(e)
        folder = args.output / ('missing-' + missing)
        folder.mkdir()
        (folder / 'kdk.xml').write_bytes(ET.tostring(tree))
        result = subprocess.run([str(binary), str(folder.resolve()),
                                 'ComplexManeuverBoundary', 'ComplexManeuverScaleRange'],
                                input=b'328 181 0 1\n', stdout=subprocess.PIPE, check=False)
        if result.returncode != 2 or result.stdout:
            raise ValueError('Missing XML setting did not reject: ' + missing)
        rejected.append(missing)
    result = dict(missing_xml_rejected=rejected, cases=len(report), maximum_error=max(r['absolute_error'] for r in report),
                  scope=__doc__, results=report)
    (args.output / 'verification.json').write_text(json.dumps(result, indent=2) + '\n')
    print(json.dumps({k: v for k, v in result.items() if k != 'results'}, indent=2))


if __name__ == '__main__':
    main()
