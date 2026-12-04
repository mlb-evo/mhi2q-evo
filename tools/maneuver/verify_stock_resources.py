#!/usr/bin/env python3
"""Host-check the renderer's resource reader against original XML and payloads."""
import argparse
import hashlib
import json
import math
from pathlib import Path
import subprocess
import sys
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from tools.firmware.extract_p5092_guidance_resources import png_dimensions

TYPES = ('size', 'float', 'number', 'bool', 'color', 'sizeArray', 'floatArray',
         'varFloatArray', 'colorArray', 'position', 'points2D')


def verify(bundle, output):
    output.mkdir(parents=True, exist_ok=False)
    probe = output / 'inspect'
    subprocess.run(['cc', '-std=c99', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined', '-g',
                    str(ROOT / 'tools/maneuver/inspect_stock_resources.c'),
                    str(ROOT / 'src/maneuver_render/stock_resources.c'),
                    str(ROOT / 'src/maneuver_render/stock_resource_png.c'), '-lm', '-o', str(probe)], check=True)
    manifest = json.loads((bundle / 'manifest.json').read_text())
    resources = {entry['path']: entry for entry in manifest['resources']}
    for name, entry in resources.items():
        if hashlib.sha256((bundle / name).read_bytes()).hexdigest() != entry['sha256']:
            raise ValueError('Resource digest mismatch: ' + name)
    xml = ET.fromstring((bundle / 'kdk.xml').read_bytes())
    expected = {}
    for element in xml:
        if element.tag == 'position':
            values = [float(element.attrib[k]) for k in ('x', 'y', 'z')]
        elif element.tag == 'points2D':
            values = [float(element.attrib[f'{axis}{i}']) for i in range(4) for axis in ('x', 'y')]
        elif element.tag in ('color', 'colorArray'):
            values = [int(v, 16) for v in element.attrib['value'].split()]
        else:
            values = list(map(float, element.attrib['value'].split()))
        expected[element.attrib['name']] = (TYPES.index(element.tag), values)
    cases = [next(name for name in resources if name.startswith(prefix) and name.endswith(suffix))
             for prefix, suffix in (('images/maneuver/', '.png'), ('guidance/', '.png'),
                                    ('textures/', '.pvr'), ('models/', '.sfc'), ('materials/', '.mtlbin'))]
    reports = []
    for index, name in enumerate(cases):
        raw, rgba = output / f'{index}.bin', output / f'{index}.rgba'
        # Exercise native lookup with stock-style uppercase/backslash names.
        data = subprocess.check_output([str(probe), str(bundle), name.upper().replace('/', '\\'), str(raw), str(rgba)])
        report = json.loads(data)
        if raw.read_bytes() != (bundle / name).read_bytes():
            raise ValueError('Native reader changed resource bytes')
        if len(report['settings']) != len(expected):
            raise ValueError('Native XML entry count differs from ElementTree')
        for entry in report['settings']:
            kind, values = expected[entry['name']]
            if entry['type'] != kind or len(entry['values']) != len(values):
                raise ValueError('Native XML type/count mismatch')
            for actual, reference in zip(entry['values'], values):
                if not math.isclose(actual, reference, rel_tol=1e-6, abs_tol=1e-6):
                    raise ValueError('Native XML value mismatch: ' + entry['name'])
        if name.endswith('.png'):
            width, height = png_dimensions(raw.read_bytes())
            if report['image'] != {'width': width, 'height': height, 'bytes': width * height * 4}:
                raise ValueError('Native PNG dimensions mismatch')
            if len(rgba.read_bytes()) != width * height * 4:
                raise ValueError('Native RGBA byte count mismatch')
        elif report['image'] is not None:
            raise ValueError('Opaque stock resource was treated as PNG')
        reports.append({'path': name, 'bytes': raw.stat().st_size, 'image': report['image']})
    result = {'resources_verified': len(resources), 'xml_entries_verified': len(expected),
              'native_reads': reports, 'sanitizers': 'address,undefined',
              'scope': 'XML and byte identity checks; PNG dimensions plus synthetic RGBA test, no GPU material/PVR/SFC execution.'}
    (output / 'verification.json').write_text(json.dumps(result, indent=2) + '\n')
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('bundle', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    result = verify(args.bundle.resolve(), args.output.resolve())
    print(result['resources_verified'], 'payload hashes;', result['xml_entries_verified'],
          'native XML entries;', len(result['native_reads']), 'native resource reads passed')


if __name__ == '__main__':
    main()
