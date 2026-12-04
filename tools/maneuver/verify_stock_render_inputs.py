#!/usr/bin/env python3
"""Check our fixed KDK lighting inputs against native defaults and property copy.

Also execute native position/normal declarations and semantic-name matching;
no actual shader, GL driver, PSF or head unit is used.
"""
import argparse
import json
from pathlib import Path
import subprocess
import sys
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from tools.firmware.emulate_p5092_kdk_render_inputs import properties, declarations, attributes
from tools.firmware.emulate_p5092_kdk_input import PATHFINDER_SHA256
from tools.firmware.emulate_p5092_kdk_material import RENDER_SYSTEM_SHA256
from tools.firmware.inspect_p5092_wireless_path import SavedELF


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
    declaration = declarations(elf)
    expected = [(0, 3, 0), (1, 3, 1)]
    assert [(d['semantic'], d['data_type'], d['binding']) for d in declaration['declarations']] == expected
    assert all(d['extra_stack_words'] == [0] * 4 for d in declaration['declarations'])
    assert [b[1:3] for b in declaration['buffer_descriptors_after_owner']] == [[36, 12], [36, 12]]
    attribute = attributes(renderer)
    binary = args.output.resolve() / 'lighting'
    subprocess.run(['cc', '-std=c99', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined', '-g',
                    str(ROOT / 'tools/maneuver/inspect_stock_lighting.c'),
                    str(ROOT / 'src/maneuver_render/stock_material.c'),
                    str(ROOT / 'src/maneuver_render/stock_resources.c'), '-lm', '-o', str(binary)], check=True)
    xml = (args.resources / 'kdk.xml').read_bytes()
    cases = [('original_xml', {}), ('explicit_lighting', {
        'LightDirection': (0, 3, 4), 'SpecularLightDirection': (2, 0, 1),
        'ArrowAmbientFactor': 0.25, 'ArrowSpecularPower': 0.5, 'ArrowShininess': 24}),
        ('different_directions', {'LightDirection': (-1, 2, -7),
                                 'SpecularLightDirection': (3, -4, -2)})]
    report = {'scope': 'Fixed-scene native initialization only. XML parser writes are injected; no animated properties or GPU execution.',
              'native_vertex_inputs': declaration, 'native_attribute_mapping': attribute, 'cases': {}}
    for name, edits in cases:
        tree = ET.fromstring(xml)
        elements = {e.attrib.get('name'): e for e in tree}
        for key, value in edits.items():
            if key not in elements:
                elements[key] = ET.SubElement(tree, 'position' if isinstance(value, tuple) else 'float', name=key)
            if isinstance(value, tuple):
                elements[key].attrib.update(zip(('x', 'y', 'z'), map(str, value)))
            else:
                elements[key].attrib['value'] = str(value)
        overrides = {}
        for key in ('LightDirection', 'SpecularLightDirection', 'ArrowAmbientFactor', 'ArrowSpecularPower', 'ArrowShininess'):
            if key in elements:
                e = elements[key]
                overrides[key] = [float(e.attrib[k]) for k in ('x', 'y', 'z')] if e.tag == 'position' else [float(e.attrib['value'])]
        folder = args.output / name
        folder.mkdir()
        (folder / 'kdk.xml').write_bytes(ET.tostring(tree))
        actual = json.loads(subprocess.check_output([str(binary), str(folder.resolve())]))
        native = properties(elf, overrides)
        assert len(actual) == len(native['properties']) == 9
        error = max(abs(a - b) for a, b in zip(actual, native['properties']))
        assert error <= 1e-6
        report['cases'][name] = {'native': native, 'c': actual, 'max_absolute_error': error}
    (args.output / 'verification.json').write_text(json.dumps(report, indent=2) + '\n')
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
