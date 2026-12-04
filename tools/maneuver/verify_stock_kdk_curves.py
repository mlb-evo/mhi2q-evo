#!/usr/bin/env python3
"""Compare our sampled-path C geometry with saved native full-road meshes."""
import argparse
import json
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[2]
COORDINATE_EPSILON = 1e-4


def close_point(a, b):
    return len(a) == len(b) and all(abs(x - y) <= COORDINATE_EPSILON for x, y in zip(a, b))


def compare_triangles(actual, meshes):
    expected = []
    for mesh in meshes:
        b, g, r = mesh['color_bgr']
        color = r << 16 | g << 8 | b
        for i in range(0, len(mesh['indices']), 3):
            expected.append({'color': color, 'p': [mesh['vertices'][j] for j in mesh['indices'][i:i + 3]]})
    if len(actual) != len(expected):
        raise ValueError('Triangle count differs')
    for triangle in actual:
        for index, native in enumerate(expected):
            if native['color'] != triangle['color']:
                continue
            if any(all(close_point(triangle['p'][i], native['p'][(i + shift) % 3]) for i in range(3))
                   for shift in range(3)):
                expected.pop(index)
                break
        else:
            raise ValueError('Oriented colored triangle mismatch: ' + str(triangle))


def overview(path, scenes):
    names = ('right90', 'left90', 's_curve', 'right90_motorway', 'left90_footway', 'right90_rotated')
    lines = ['<svg xmlns="http://www.w3.org/2000/svg" width="1080" height="720" viewBox="0 0 1080 720">',
             '<rect width="1080" height="720" fill="#20242a"/>',
             '<g fill="white" font-family="sans-serif"><text x="20" y="28" font-size="18">Our C geometry: sampled turns and S-curve</text>',
             '<text x="20" y="51" font-size="12">Original XML widths/colors; our offsets, surface and separate border bands. Top view, no stock camera/materials.</text></g>']
    for index, name in enumerate(names):
        scene = scenes[name]
        points = [p for t in scene['triangles'] for p in t['p']]
        lo = [min(p[i] for p in points) for i in (0, 1)]
        hi = [max(p[i] for p in points) for i in (0, 1)]
        scale = 230 / max(b - a for a, b in zip(lo, hi))
        cx, cy = 180 + 360 * (index % 3), 210 + 310 * (index // 3)
        for t in scene['triangles']:
            coords = ' '.join('%.6f,%.6f' % (cx + (p[0] - (lo[0] + hi[0]) / 2) * scale,
                                           cy - (p[1] - (lo[1] + hi[1]) / 2) * scale) for p in t['p'])
            color = '#%06x' % t['color']
            lines.append('<polygon points="%s" fill="%s" stroke="%s" stroke-width="0.25"/>' % (coords, color, color))
        lines.append('<text x="%d" y="%d" fill="white" font-family="sans-serif">%s</text>' % (cx - 150, cy + 145, name))
    path.write_text('\n'.join(lines) + '\n</svg>\n')


def verify(resources, reference, output):
    output.mkdir(parents=True, exist_ok=False)
    binary = output / 'build-road'
    subprocess.run(['cc', '-std=c99', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined', '-g',
                    str(ROOT / 'tools/maneuver/build_stock_kdk_road.c'),
                    str(ROOT / 'src/maneuver_render/stock_kdk_geometry.c'),
                    str(ROOT / 'src/maneuver_render/stock_kdk_offset.c'),
                    str(ROOT / 'src/maneuver_render/stock_resources.c'), '-lm', '-o', str(binary)], check=True)
    scenes, checks = {}, {}
    for name, scene in json.loads(reference.read_text())['fixtures'].items():
        words = [scene['class'], scene['lanes'], len(scene['axis'])]
        words.extend(v for p in scene['axis'] for v in p)
        actual = json.loads(subprocess.check_output([str(binary), str(resources)],
                            input=(' '.join(map(str, words)) + '\n').encode()))
        if len(actual['sides']) != len(scene['sides']):
            raise ValueError('Side count mismatch: ' + name)
        for a, b in zip(actual['sides'], scene['sides']):
            if len(a) != len(b) or not all(close_point(p, q) for p, q in zip(a, b)):
                raise ValueError('Native offset mismatch: ' + name)
        try:
            compare_triangles(actual['triangles'], scene['meshes'])
        except ValueError as error:
            raise ValueError(name + ': ' + str(error)) from error
        scenes[name] = actual
        checks[name] = {'triangles': len(actual['triangles']), 'sides_and_colored_oriented_triangles_match': True}
        (output / (name + '.json')).write_text(json.dumps(actual, indent=2) + '\n')
    overview(output / 'overview.svg', scenes)
    report = {'fixtures': checks, 'coordinate_absolute_epsilon': COORDINATE_EPSILON,
              'input': 'Sampled axes/classes/lane counts + original XML only; native sides/meshes are comparison data.',
              'scope': 'Planar local miters with turns <=45 degrees; synthetic axis samples, no native radius/camera recovery.'}
    (output / 'verification.json').write_text(json.dumps(report, indent=2) + '\n')
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('resources', type=Path)
    parser.add_argument('reference', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    result = verify(args.resources.resolve(), args.reference, args.output.resolve())
    print(len(result['fixtures']), 'curved-road scenes match native sides and colored oriented triangles')


if __name__ == '__main__':
    main()
