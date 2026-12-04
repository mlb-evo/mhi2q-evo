#!/usr/bin/env python3
"""Compare the full C fixed-frame MVP with original camera + RenderSystem ARM.

No GPU/shader execution. Original NEON matrix multiplication and framework
uniform upload run with two explicit GL receivers inside local Unicorn.
"""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from tools.firmware.emulate_p5092_kdk_mvp import native_mvp, SYNTHETIC_LOCATION, transpose
from tools.firmware.emulate_p5092_kdk_camera import build as native_camera
from tools.firmware.emulate_p5092_kdk_input import PATHFINDER_SHA256
from tools.firmware.emulate_p5092_kdk_material import RENDER_SYSTEM_SHA256
from tools.firmware.inspect_p5092_kdk_material import MATERIAL_SHA256
from tools.firmware.inspect_p5092_wireless_path import SavedELF

IDENTITY = [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1]
MATRIX_EPSILON = 1e-4


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('pathfinder', type=Path)
    parser.add_argument('render_system', type=Path)
    parser.add_argument('resources', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=False)
    elf = SavedELF(args.pathfinder, PATHFINDER_SHA256)
    renderer = SavedELF(args.render_system, RENDER_SYSTEM_SHA256)
    material = args.resources / 'materials/colorspecular.mtlbin'
    assert hashlib.sha256(material.read_bytes()).hexdigest() == MATERIAL_SHA256
    binary = args.output.resolve() / 'frame'
    subprocess.run(['cc', '-std=c99', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined', '-g',
                    str(ROOT / 'tools/maneuver/inspect_stock_frame.c'),
                    str(ROOT / 'src/maneuver_render/stock_material.c'),
                    str(ROOT / 'src/maneuver_render/stock_kdk_camera.c'),
                    str(ROOT / 'src/maneuver_render/stock_resources.c'), '-lm', '-o', str(binary)], check=True)
    xml = (args.resources / 'kdk.xml').read_bytes()
    cases = [('original_328x181', 328, 181, (0, 0, 1), {}),
             ('portrait', 181, 328, (0, 0, 1), {}),
             ('asymmetric', 640, 360, (0.1, 0.2, 1), {
                 'CameraPosition': (35, -240, 170), 'CameraTarget': (12, 30, -7),
                 'CameraAngle': 54, 'CameraNearD': 3, 'CameraFarD': 1500})]
    report = {'scope': 'C fixed frame and native camera/NEON composition/GL receiver; identity model; no shader or GPU execution.',
              'absolute_tolerance': MATRIX_EPSILON, 'cases': {}}
    for name, width, height, up, changes in cases:
        tree = ET.fromstring(xml)
        elements = {e.attrib.get('name'): e for e in tree}
        for key, value in changes.items():
            if isinstance(value, tuple):
                elements[key].attrib.update(zip(('x', 'y', 'z'), map(str, value)))
            else:
                elements[key].attrib['value'] = str(value)
        folder = args.output / name
        (folder / 'materials').mkdir(parents=True)
        (folder / 'kdk.xml').write_bytes(xml if not changes else ET.tostring(tree))
        shutil.copyfile(material, folder / 'materials/colorspecular.mtlbin')
        actual = json.loads(subprocess.check_output([str(binary), str(folder.resolve())],
                            input=('%d %d %s\n' % (width, height, ' '.join(map(str, up)))).encode()))
        point = lambda key: [float(elements[key].attrib[k]) for k in ('x', 'y', 'z')]
        scalar = lambda key: float(elements[key].attrib['value'])
        camera = native_camera(elf, point('CameraPosition'), point('CameraTarget'), up,
                               scalar('CameraAngle'), scalar('CameraNearD'), scalar('CameraFarD'), width, height)
        native = native_mvp(renderer, camera['projection'], camera['view'], IDENTITY, SYNTHETIC_LOCATION)
        assert actual['material_uniform_count'] == 8 and actual['program_bytes'] == 5758
        errors = {}
        for key in ('view', 'normal', 'projection'):
            errors[key] = max(abs(a - b) for a, b in zip(actual[key], camera[key]))
        expected = native['uploads'][0]['values']
        errors['u_mvpMatrix'] = max(abs(a - b) for a, b in zip(actual['u_mvpMatrix'], expected))
        assert all(error <= MATRIX_EPSILON for error in errors.values()), errors
        report['cases'][name] = {'c': actual, 'native': native, 'max_absolute_errors': errors}
    # Independent noncommuting literal vector proves multiplication order, not
    # just identity-model agreement. This is an oracle check, not a claim that
    # our fixed-frame renderer supports arbitrary model/normal transformations.
    projection = transpose([2,0,0,0,0,3,0,0,0,0,4,5,0,0,-1,0])
    view = transpose([1,0,0,6,0,1,0,7,0,0,1,8,0,0,0,1])
    model = transpose([1,0,0,9,0,2,0,10,0,0,3,11,0,0,0,1])
    literal = native_mvp(renderer, projection, view, model, SYNTHETIC_LOCATION)
    assert literal['uploads'][0]['values'] == [2,0,0,0,0,6,0,0,0,0,12,-3,30,51,81,-19]
    report['noncommuting_literal_order_check'] = literal
    absent = native_mvp(renderer, projection, view, model, -1)
    assert absent['uploads'] == []
    report['native_missing_builtin_skips_upload'] = absent
    (args.output / 'verification.json').write_text(json.dumps(report, indent=2) + '\n')
    print(json.dumps({'cases': {name: result['max_absolute_errors'] for name, result in report['cases'].items()},
                      'literal_order_check': True, 'native_missing_builtin_skips_upload': True}, indent=2))


if __name__ == '__main__':
    main()
