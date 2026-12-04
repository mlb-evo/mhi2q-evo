#!/usr/bin/env python3
"""Compare our resource-driven C road builder with saved native mesh references.

Only road axes/classes/lane counts and original KDX reach the C builder.
Native contours, cuts and triangles are used exclusively for comparison.
"""
import argparse
from collections import Counter
import json
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[2]
COORDINATE_DECIMALS = 4
SYNTHETIC_LANES = 3  # Same input environment as the native reference generator.


def canonical(color, points):
    p = [tuple(round(v, COORDINATE_DECIMALS) for v in point) for point in points]
    return color, min(tuple(p[index:] + p[:index]) for index in range(3))


def oriented_triangles_close(actual, expected):
    """Absolute tolerance avoids decimal-bin boundaries splitting one-ULP peers.

    Preserve color, multiplicity and cyclic orientation; reversed faces do not
    match. Independent saved-ARM vertices remain the only reference.
    """
    epsilon = 10 ** -COORDINATE_DECIMALS
    remaining = list(expected)
    max_error = 0.0
    for color, points in actual:
        candidates = []
        for index, (wanted_color, wanted_points) in enumerate(remaining):
            if color != wanted_color:
                continue
            error = min(max(abs(points[j][k] - wanted_points[(j + rotation) % 3][k])
                            for j in range(3) for k in range(3)) for rotation in range(3))
            if error <= epsilon:
                candidates.append((error, index))
        if not candidates:
            return False, None
        error, index = min(candidates)
        max_error = max(max_error, error)
        remaining.pop(index)
    return not remaining, max_error


def input_text(scene):
    words = [len(scene['roads'])]
    for road in scene['roads']:
        axis = road.get('axis', [[0, 0, 0], road['end']])
        words.extend([road['class'], SYNTHETIC_LANES, len(axis)])
        words.extend(v for p in axis for v in p)
    return ' '.join(map(str, words)) + '\n'


def overview(path, scenes):
    names = ('t', 'cross', 'y', 't_rotated', 't_mixed_widths', 't_permuted')
    lines = ['<svg xmlns="http://www.w3.org/2000/svg" width="960" height="640" viewBox="0 0 960 640">',
             '<rect width="960" height="640" fill="#20242a"/>',
             '<g fill="#eeeeee" font-family="sans-serif"><text x="20" y="25" font-size="17">Our C road builder / original KDX widths and colors</text>',
             '<text x="20" y="47" font-size="12">Axes/classes + original XML only; Crossing, cuts and road meshes are computed by our C code.</text></g>']
    for index, name in enumerate(names):
        cx, cy = 160 + index % 3 * 320, 185 + index // 3 * 285
        for triangle in scenes[name]['triangles']:
            color = '#%06x' % triangle['color']
            points = ' '.join('%g,%g' % (cx + p[0] * 1.1, cy - p[1] * 1.1) for p in triangle['p'])
            lines.append('<polygon points="%s" fill="%s" stroke="%s" stroke-width="0.15"/>' % (points, color, color))
        lines.append('<text x="%g" y="%g" fill="#eeeeee" font-family="sans-serif" font-size="13">%s</text>' % (cx - 140, cy + 135, name))
    lines.append('</svg>')
    path.write_text('\n'.join(lines) + '\n')


def build_adapter(binary):
    subprocess.run(['cc', '-std=c99', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined', '-g',
                    str(ROOT / 'tools/maneuver/build_stock_kdk.c'),
                    str(ROOT / 'src/maneuver_render/stock_kdk_geometry.c'),
                    str(ROOT / 'src/maneuver_render/stock_kdk_crossing.c'),
                    str(ROOT / 'src/maneuver_render/stock_kdk_offset.c'),
                    str(ROOT / 'src/maneuver_render/stock_resources.c'), '-lm', '-o', str(binary)], check=True)


def verify(resources, reference, output):
    output.mkdir(parents=True, exist_ok=False)
    binary = output / 'build-kdk'
    build_adapter(binary)
    native = json.loads(reference.read_text())
    scenes, checks = {}, {}
    for name, scene in native['fixtures'].items():
        text = input_text(scene)
        result = json.loads(subprocess.check_output([str(binary), str(resources)], input=text.encode()))
        prepared = result['prepared']
        expected_center = [p for road in scene['prepared'][1:] + scene['prepared'][:1] for p in road['fill']]
        rounded = lambda points: [tuple(round(v, COORDINATE_DECIMALS) for v in p) for p in points]
        if prepared['central_class'] != scene['central_class'] or rounded(prepared['central_contour']) != rounded(expected_center):
            raise ValueError('Native central contour/class mismatch: ' + name)
        for index, road in enumerate(scene['roads']):
            # Native skips trim calls when all cuts are zero. Compare values
            # returned by its actual cut accessor rather than inferring calls.
            cuts = {(c['terminal'], c['side'], c['border']): c['fraction']
                    for c in scene['cut_trace'] if c['road'] == road['id']}
            if len(cuts) != 8:
                raise ValueError('Native cut accessor count mismatch: ' + name)
            expected_cuts = [[cuts[terminal, side, border] for terminal in (False, True)]
                             for side, border in ((0, 0), (1, 0), (0, 1), (1, 1))]
            actual_cuts = prepared['cuts'][index]
            if len(actual_cuts) != len(expected_cuts):
                raise ValueError('Native cut count mismatch')
            for actual_pair, expected_pair in zip(actual_cuts, expected_cuts):
                if any(abs(a - b) > 1e-6 for a, b in zip(actual_pair, expected_pair)):
                    raise ValueError('Native cut fraction mismatch: ' + name)
        expected = Counter()
        expected_raw = []
        for mesh in scene['meshes']:
            b, g, r = mesh['color_bgr']
            color = (r << 16) | (g << 8) | b
            for at in range(0, len(mesh['indices']), 3):
                points = [mesh['vertices'][i] for i in mesh['indices'][at:at + 3]]
                expected[canonical(color, points)] += 1
                expected_raw.append((color, points))
        actual = Counter(canonical(t['color'], t['p']) for t in result['triangles'])
        max_error = 0.0
        if actual != expected:
            close, max_error = oriented_triangles_close(
                [(t['color'], t['p']) for t in result['triangles']], expected_raw)
            if not close:
                raise ValueError('Native colored triangle mismatch: ' + name +
                                 f'; missing={sum((expected - actual).values())}, extra={sum((actual - expected).values())}')
        scenes[name] = result
        checks[name] = {'triangles': len(result['triangles']), 'colored_oriented_triangles_match': True, 'central_contour_and_class_match': True, 'cut_fractions_match': True, 'triangle_absolute_tolerance': 10 ** -COORDINATE_DECIMALS, 'boundary_max_error': max_error}
        (output / (name + '.input')).write_text(text)
        (output / (name + '.json')).write_text(json.dumps(result, indent=2) + '\n')
    overview(output / 'overview.svg', scenes)
    report = {'fixtures': checks, 'coordinate_decimals': COORDINATE_DECIMALS,
              'input': 'Road axes, classes, lane counts and original KDX only.',
              'scope': 'Straight planar 2/3/4-way crossings without lane-direction/continuation hints; camera, curved paths and route selection are outside this component.'}
    (output / 'verification.json').write_text(json.dumps(report, indent=2) + '\n')
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('resources', type=Path)
    parser.add_argument('reference', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    report = verify(args.resources.resolve(), args.reference, args.output.resolve())
    print(len(report['fixtures']), 'C scenes match native colored oriented triangles under ASan/UBSan')


if __name__ == '__main__':
    main()
