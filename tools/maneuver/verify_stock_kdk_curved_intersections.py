#!/usr/bin/env python3
"""Audit complete curved junctions: saved ARM reference versus our C plus XML."""
import argparse
import gc
import json
import math
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from tools.firmware.emulate_p5092_kdk_intersection import build_paths, mesh_checks
from tools.firmware.emulate_p5092_kdk_input import PATHFINDER_SHA256
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.inspect_p5092_stock_rgi import geometry_profile
from tools.maneuver.verify_stock_kdk_geometry import build_adapter, input_text
from tools.maneuver.verify_stock_kdk_curves import close_point, compare_triangles, COORDINATE_EPSILON

CUT_EPSILON = 1e-6
SIDES = ((0, 0), (1, 0), (0, 1), (1, 1))


def fixtures():
    origin = (0, 0, 0)
    yield 't_reflex', [([origin, (45, -80, 0)], 4),
                       ([origin, (-60, 120, 0)], 4), ([origin, (25, 15, 0)], 4)]
    e, n, w, s = [[origin, end] for end in ((100, 0, 0), (0, 100, 0), (-100, 0, 0), (0, -100, 0))]
    late = [origin, (30, 0, 0), (60, 10, 0), (100, 40, 0)]
    early = [origin, (2, 0, 0), (4, .2, 0), (8, 1.2, 0), (20, 6, 0), (60, 30, 0), (100, 50, 0)]
    north_early = [(-y, x, z) for x, y, z in early]
    yield 't_late', [(late, 4), (n, 4), (w, 4)]
    smooth = [origin, (30, 0, 0)]
    smooth.extend((30 + 30 * math.sin(i * math.pi / 24),
                   30 * (1 - math.cos(i * math.pi / 24)), 0) for i in range(1, 13))
    smooth.append((60, 70, 0))
    yield 't_smooth', [(smooth, 4), (n, 4), (w, 4)]
    yield 't_early', [(early, 4), (n, 4), (w, 4)]
    yield 't_both_early', [(early, 4), (north_early, 4), (w, 4)]
    yield 't_mixed', [(early, 0), (n, 3), (w, 6)]
    yield 't_permuted', [(w, 4), (n, 4), (early, 4)]
    yield 't_short_samples', [([origin, (2, 0, 0), (4, 0, 0), (100, 0, 0)], 4), (n, 4), (w, 4)]
    yield 'cross_early', [(early, 4), (n, 4), (w, 4), (s, 4)]
    fork = []
    for angle in (0, 2 * math.pi / 3, 4 * math.pi / 3):
        c, t = math.cos(angle), math.sin(angle)
        fork.append(([(c * x - t * y, t * x + c * y, z) for x, y, z in late], 4))
    yield 'fork_curved', fork


def compare(scene, actual):
    expected_center = [p for r in scene['prepared'][1:] + scene['prepared'][:1] for p in r['fill']]
    prepared = actual['prepared']
    if prepared['central_class'] != scene['central_class']:
        raise ValueError('Central class mismatch')
    if len(expected_center) != len(prepared['central_contour']) or not all(
            close_point(a, b) for a, b in zip(expected_center, prepared['central_contour'])):
        raise ValueError('Central contour mismatch')
    removed = 0
    for index, road in enumerate(scene['roads']):
        cuts = {(c['terminal'], c['side'], c['border']): c['fraction']
                for c in scene['cut_trace'] if c['road'] == road['id']}
        if len(cuts) != 8:
            raise ValueError('Missing native cut accessor values')
        expected_cuts = [[cuts[terminal, side, border] for terminal in (False, True)] for side, border in SIDES]
        if len(prepared['cuts'][index]) != len(expected_cuts):
            raise ValueError('Cut count mismatch')
        for a, b in zip(prepared['cuts'][index], expected_cuts):
            if len(a) != 2 or any(abs(x - y) > CUT_EPSILON for x, y in zip(a, b)):
                raise ValueError('Cut fraction mismatch')
        trims = [t for t in scene['trim_trace'] if t['road'] == road['id']]
        original = [road['sides'][f'{d},{b}'] for d, b in ((1, 0), (0, 0), (1, 1), (0, 1))]
        expected = [t['after'] for t in trims] if trims else original
        if len(expected) != 4 or len(prepared['trimmed'][index]) != 4:
            raise ValueError('Missing side arrays')
        for before, a, b in zip(original, expected, prepared['trimmed'][index]):
            if len(a) != len(b) or not all(close_point(x, y) for x, y in zip(a, b)):
                raise ValueError('Trimmed side mismatch')
            removed += len(before) - len(a)
    compare_triangles(actual['triangles'], scene['meshes'])
    return {'triangles': len(actual['triangles']), 'removed_side_points': removed,
            'contour_class_cuts_trimmed_sides_and_colored_oriented_triangles_match': True}


def overview(path, scenes):
    names = ('t_smooth', 't_early', 't_both_early', 't_mixed', 'cross_early', 'fork_curved')
    lines = ['<svg xmlns="http://www.w3.org/2000/svg" width="1200" height="800" viewBox="0 0 1200 800">',
             '<rect width="1200" height="800" fill="#20242a"/>',
             '<g fill="white" font-family="sans-serif"><text x="25" y="30" font-size="19">Our C geometry: complete curved junctions</text>',
             '<text x="25" y="52" font-size="12">Sampled axes + original XML only; center, four side cuts, asphalt and borders computed by our C code.</text></g>']
    for index, name in enumerate(names):
        points = [p for t in scenes[name]['triangles'] for p in t['p']]
        lo, hi = [[f(p[i] for p in points) for i in (0, 1)] for f in (min, max)]
        scale = 250 / max(b - a for a, b in zip(lo, hi))
        cx, cy = 200 + 400 * (index % 3), 220 + 350 * (index // 3)
        paths = {}
        for t in scenes[name]['triangles']:
            coords = [(cx + (p[0] - (lo[0] + hi[0]) / 2) * scale,
                       cy - (p[1] - (lo[1] + hi[1]) / 2) * scale) for p in t['p']]
            paths.setdefault(t['color'], []).append('M' + ' L'.join('%.6f %.6f' % p for p in coords) + ' Z')
        for color, paths_for_color in paths.items():
            lines.append('<path d="%s" fill="#%06x"/>' % (' '.join(paths_for_color), color))
        lines.append('<text x="%d" y="%d" fill="white" font-family="sans-serif">%s</text>' % (cx - 175, cy + 155, name))
    path.write_text('\n'.join(lines) + '\n</svg>\n')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('pathfinder', type=Path)
    parser.add_argument('resources', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=False)
    elf = SavedELF(args.pathfinder, PATHFINDER_SHA256)
    profile = geometry_profile((args.resources / 'kdk.xml').read_bytes(), 'kdk.xml')
    binary = args.output.resolve() / 'build-kdk'
    build_adapter(binary)
    native, scenes, checks = {}, {}, {}
    for name, roads in fixtures():
        scene = build_paths(elf, profile, roads)
        scene['checks'] = mesh_checks(scene['meshes'])
        native[name] = scene
        actual = json.loads(subprocess.check_output([str(binary), str(args.resources.resolve())], input=input_text(scene).encode()))
        (args.output / (name + '.json')).write_text(json.dumps(actual, indent=2) + '\n')
        try:
            checks[name] = compare(scene, actual)
        except ValueError as error:
            (args.output / 'native.json').write_text(json.dumps({'fixtures': native}, indent=2) + '\n')
            raise ValueError(name + ': ' + str(error)) from error
        scenes[name] = actual
        print(name, checks[name]['triangles'], 'matching triangles;', checks[name]['removed_side_points'], 'side points removed')
        gc.collect()
    (args.output / 'native.json').write_text(json.dumps({'sha256': elf.sha256, 'fixtures': native}, indent=2) + '\n')
    (args.output / 'verification.json').write_text(json.dumps({'fixtures': checks,
        'coordinate_absolute_epsilon': COORDINATE_EPSILON, 'cut_absolute_epsilon': CUT_EPSILON,
        'input': 'Full sampled axes/classes/lane counts and original XML; no native contours or cuts.'}, indent=2) + '\n')
    overview(args.output / 'overview.svg', scenes)


if __name__ == '__main__':
    main()
