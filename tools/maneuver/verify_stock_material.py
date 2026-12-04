#!/usr/bin/env python3
"""Compare C decoding with saved ARM and original arrow/road material bytes.

No GL context, graphics driver, shader execution or HU connection.
"""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from tools.firmware.inspect_p5092_kdk_material import decode_material, MATERIAL_SHA256, ROAD_MATERIAL_SHA256, TAG_UNIFORM_NAMES, TAG_PROGRAM_BINARY, SECTION_HEADER
from tools.firmware.emulate_p5092_kdk_material import native_decode, native_uniforms, WORDS
from tools.firmware.emulate_p5092_kdk_input import PATHFINDER_SHA256
from tools.firmware.emulate_p5092_kdk_road_material import native_names, selection, common_uniforms, vertex_inputs
from tools.firmware.inspect_p5092_wireless_path import SavedELF


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('pathfinder', type=Path)
    parser.add_argument('resources', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=False)
    source = (args.resources / 'materials/colorspecular.mtlbin').read_bytes()
    if hashlib.sha256(source).hexdigest() != MATERIAL_SHA256:
        raise ValueError('Unsupported original material')
    elf = SavedELF(args.pathfinder, PATHFINDER_SHA256)
    for address, expected in WORDS.items():
        if elf.word(address) != expected:
            raise ValueError('Changed native uniform/decoder instruction')
    decoded = decode_material(source)
    for section in decoded['sections']:
        if section['tag'] in (TAG_UNIFORM_NAMES, TAG_PROGRAM_BINARY):
            at = section['offset']
            result = native_decode(elf, source[at + SECTION_HEADER.size:at + section['size']])
            key = 'uniform_payload' if section['tag'] == TAG_UNIFORM_NAMES else 'program_binary'
            assert result == decoded[key]
    binary = args.output.resolve() / 'inspect-material'
    subprocess.run(['cc', '-std=c99', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined', '-g',
                    str(ROOT / 'tools/maneuver/inspect_stock_material.c'),
                    str(ROOT / 'src/maneuver_render/stock_material.c'),
                    str(ROOT / 'src/maneuver_render/stock_resources.c'), '-lm', '-o', str(binary)], check=True)
    program = args.output.resolve() / 'ColorSpecular.c.program.bin'
    road_program = args.output.resolve() / 'ColorFadeoutLighting.c.program.bin'
    actual = json.loads(subprocess.check_output([str(binary), str(args.resources.resolve()), str(program), str(road_program)]))
    road_source = (args.resources / 'materials/colorfadeoutlighting.mtlbin').read_bytes()
    if hashlib.sha256(road_source).hexdigest() != ROAD_MATERIAL_SHA256:
        raise ValueError('Unsupported original road material')
    road = decode_material(road_source)
    for key in ('version', 'binary_format', 'uniforms'):
        assert actual['road'][key] == road[key], key
    assert road_program.read_bytes() == road['program_binary']
    for section in road['sections']:
        at = section['offset']
        payload = road_source[at + SECTION_HEADER.size:at + section['size']]
        if section['tag'] == TAG_UNIFORM_NAMES:
            names_bytes, count = native_names(elf, payload)
            assert names_bytes == road['uniform_payload'] + b'\0'
            assert count == len(road['uniforms']) == 5
        elif section['tag'] == TAG_PROGRAM_BINARY:
            assert native_decode(elf, payload) == road_program.read_bytes()
    road_report = {
        'material_sha256': hashlib.sha256(road_source).hexdigest(),
        'program_sha256': hashlib.sha256(road_program.read_bytes()).hexdigest(),
        'program_bytes': len(road['program_binary']), 'uniforms': road['uniforms'],
        'native_names_count': count, 'encoded_names_end_without_nul': True,
        'selection': selection(elf), 'vertex_inputs': vertex_inputs(elf),
        'common_uniforms': common_uniforms(elf, 700, 1400, [21, 19, 16], [0, 3, 4]),
        'unequal_fixture_uniforms': common_uniforms(elf, 12, 44, [222, 138, 82], [2, -3, 6]),
        'c_python_native_program_bytes_equal': True,
        'scope': 'Synthetic properties fade byte; XML-to-fade propagation and GPU execution not verified.'}
    assert road['uniform_payload'][-1:] != b'\0'
    (args.output / 'road-verification.json').write_text(json.dumps(road_report, indent=2) + '\n')
    assert program.read_bytes() == decoded['program_binary']
    for key in ('version', 'binary_format', 'uniforms'):
        assert actual[key] == decoded[key], key
    native_road = road_report['common_uniforms']
    for name in ('u_lightVec', 'u_ambient', 'u_fogStart', 'u_fogEnd'):
        values = actual['road_synthetic_uniforms'][name]
        assert len(values) == len(native_road[name])
        assert max(abs(a - b) for a, b in zip(values, native_road[name])) < 1e-6, name
    assert actual['road_synthetic_uniforms']['u_mvpMatrix'] == [float(i) for i in range(41,57)]
    native = native_uniforms(elf)
    assert actual['synthetic_uniforms'].keys() == native.keys()
    errors = {}
    for name, values in native.items():
        result = actual['synthetic_uniforms'][name]
        assert len(result) == len(values)
        errors[name] = max(abs(a - b) for a, b in zip(values, result))
        if errors[name] > 1e-6:
            raise ValueError('Uniform differs: ' + name)
    report = {'material_sha256': MATERIAL_SHA256, 'program_bytes': len(decoded['program_binary']),
              'program_sha256': hashlib.sha256(program.read_bytes()).hexdigest(),
              'c_python_native_program_bytes_equal': True, 'uniforms': actual['uniforms'],
              'road': road_report,
              'uniform_max_absolute_errors': errors,
              'scope': 'Original arrow/road files and native ARM arithmetic; synthetic properties; no GPU execution.'}
    (args.output / 'c.json').write_text(json.dumps(actual, indent=2) + '\n')
    (args.output / 'native-uniforms.json').write_text(json.dumps(native, indent=2) + '\n')
    (args.output / 'verification.json').write_text(json.dumps(report, indent=2) + '\n')
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
