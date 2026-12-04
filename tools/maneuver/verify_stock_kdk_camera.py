#!/usr/bin/env python3
"""Compare our fixed XML camera to saved ARM; export an unlit perspective preview."""
import argparse
import json
from pathlib import Path
import subprocess
import sys
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from tools.firmware.emulate_p5092_kdk_camera import build
from tools.firmware.emulate_p5092_kdk_input import PATHFINDER_SHA256
from tools.firmware.inspect_p5092_wireless_path import SavedELF

MATRIX_EPSILON = 1e-4


def settings(xml):
    elements = {e.attrib.get('name'): e for e in ET.fromstring(xml)}
    result = {}
    for name in ('CameraPosition', 'CameraTarget'):
        result[name] = [float(elements[name].attrib[k]) for k in ('x', 'y', 'z')]
    for name in ('CameraAngle', 'CameraNearD', 'CameraFarD', 'CameraScale'):
        result[name] = float(elements[name].attrib['value'])
    return result


def transform(matrix, point):
    return [sum(matrix[4 * c + r] * v for c, v in enumerate([*point, 1])) for r in range(4)]


def preview(directory, scenes, camera):
    names = ('straight', 'right90', 'left90', 'fork_right', 'fork_left', 'curved_exit')
    lines = ['<svg xmlns="http://www.w3.org/2000/svg" width="1200" height="620" viewBox="0 0 1200 620">',
             '<rect width="1200" height="620" fill="#20242a"/>',
             '<g fill="white" font-family="sans-serif"><text x="24" y="30" font-size="20">Our C meshes with the verified fixed XML camera</text>',
             '<text x="24" y="52" font-size="13">328 x 181; FOV 27 degrees. Original XML colors, unlit. No GPU ColorSpecular or automatic camera fitting.</text></g>']
    matrix = camera['view_projection']
    for index, name in enumerate(names):
        x, y = 36 + 400 * (index % 3), 90 + 260 * (index // 3)
        lines.append('<defs><clipPath id="p%d"><rect x="%d" y="%d" width="328" height="181"/></clipPath></defs>' % (index, x, y))
        lines.append('<rect x="%d" y="%d" width="328" height="181" fill="#101419"/>' % (x, y))
        triangles = json.loads((scenes / (name + '.roads.json')).read_text())['triangles']
        triangles += json.loads((scenes / (name + '.json')).read_text())['triangles']
        # Painter preview only; the C camera remains independent of this exporter.
        triangles.sort(key=lambda t: sum(transform(camera['view'], p)[2] for p in t['p']))
        lines.append('<g clip-path="url(#p%d)">' % index)
        for triangle in triangles:
            clip = [transform(matrix, p) for p in triangle['p']]
            if any(p[3] <= 0 or abs(p[2]) > p[3] for p in clip):
                raise ValueError('Preview requires homogeneous clipping for this scene')
            points = [(x + (p[0] / p[3] + 1) * 164, y + (1 - p[1] / p[3]) * 90.5) for p in clip]
            lines.append('<path d="M%s Z" fill="#%06x"/>' % (' L'.join('%.6f %.6f' % p for p in points), triangle['color']))
        lines.append('</g><text x="%d" y="%d" fill="white" font-family="sans-serif" font-size="16">%s</text>' % (x, y + 208, name))
    (directory / 'overview.svg').write_text('\n'.join(lines) + '\n</svg>\n')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('pathfinder', type=Path)
    parser.add_argument('resources', type=Path)
    parser.add_argument('arrow_scenes', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=False)
    binary = args.output.resolve() / 'camera'
    subprocess.run(['cc', '-std=c99', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined', '-g',
                    str(ROOT / 'tools/maneuver/build_stock_kdk_camera.c'),
                    str(ROOT / 'src/maneuver_render/stock_kdk_camera.c'),
                    str(ROOT / 'src/maneuver_render/stock_resources.c'), '-lm', '-o', str(binary)], check=True)
    elf = SavedELF(args.pathfinder, PATHFINDER_SHA256)
    xml = (args.resources / 'kdk.xml').read_bytes()
    references, checks = {}, {}
    cases = [('stock_328x181', 328, 181, (0, 0, 1), {}),
             ('stock_210x153', 210, 153, (0, 0, 1), {}),
             ('portrait', 181, 328, (0, 0, 1), {}),
             ('zoom_out', 328, 181, (0, 0, 1), {'CameraScale': .4}),
             ('zoom_in', 328, 181, (0, 0, 1), {'CameraScale': 1.5}),
             ('asymmetric', 640, 360, (0.1, 0.2, 1), {
                 'CameraPosition': (35, -240, 170), 'CameraTarget': (12, 30, -7),
                 'CameraAngle': 54, 'CameraNearD': 3, 'CameraFarD': 1500}),
             ('wide_fov', 400, 400, (0, 1, 0.4), {
                 'CameraPosition': (-91, -120, 83), 'CameraTarget': (-14, 42, 6),
                 'CameraAngle': 101, 'CameraNearD': 0.5, 'CameraFarD': 700})]
    for name, width, height, up, changes in cases:
        tree = ET.fromstring(xml)
        for e in tree:
            key = e.attrib.get('name')
            if key not in changes:
                continue
            value = changes[key]
            if isinstance(value, tuple):
                e.attrib.update(zip(('x', 'y', 'z'), map(str, value)))
            else:
                e.attrib['value'] = str(value)
        case_xml = ET.tostring(tree)
        folder = args.output / name
        folder.mkdir()
        (folder / 'kdk.xml').write_bytes(case_xml)
        cfg = settings(case_xml)
        native = build(elf, cfg['CameraPosition'], cfg['CameraTarget'], up, cfg['CameraAngle'],
                       cfg['CameraNearD'], cfg['CameraFarD'], width, height, cfg['CameraScale'])
        actual = json.loads(subprocess.check_output([str(binary), str(folder.resolve())],
                            input=('%d %d %s\n' % (width, height, ' '.join(map(str, up)))).encode()))
        errors = {}
        for key in native:
            assert len(native[key]) == len(actual[key])
            errors[key] = max(abs(a - b) for a, b in zip(native[key], actual[key]))
            if errors[key] > MATRIX_EPSILON:
                raise ValueError('%s %s differs: %s' % (name, key, errors[key]))
        references[name] = {'settings': cfg, 'up': up, 'viewport': [width, height], 'native': native, 'c': actual}
        checks[name] = errors
    (args.output / 'verification.json').write_text(json.dumps({'absolute_tolerance': MATRIX_EPSILON, 'max_errors': checks}, indent=2) + '\n')
    (args.output / 'matrices.json').write_text(json.dumps(references, indent=2) + '\n')
    preview(args.output, args.arrow_scenes, references['stock_328x181']['c'])
    print(json.dumps(checks, indent=2))


if __name__ == '__main__':
    main()
