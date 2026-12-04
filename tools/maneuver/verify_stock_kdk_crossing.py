#!/usr/bin/env python3
"""Audit our Crossing preparation against hash-pinned saved ARM on fixed scenes.

The native library is used only as a host reference. Our C executable receives
road axes/classes/lane counts and loads the original KDX from the resource root.
"""
import argparse
import gc
import json
import math
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from tools.firmware.emulate_p5092_kdk_intersection import build, fixtures, mesh_checks
from tools.firmware.emulate_p5092_kdk_input import PATHFINDER_SHA256
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.inspect_p5092_stock_rgi import geometry_profile
from tools.maneuver.verify_stock_kdk_geometry import verify


def audit_scenes():
    yield from fixtures()
    for count in (6, 8, 20):
        yield 'radial_%d' % count, [((200*math.cos(2*math.pi*i/count),
                                    200*math.sin(2*math.pi*i/count), 0), 4)
                                   for i in range(count)]
    e, n, w, s = (100, 0, 0), (0, 100, 0), (-100, 0, 0), (0, -100, 0)
    yield 't_cyclic', [(w, 4), (e, 4), (n, 4)]
    yield 't_reversed_middle', [(e, 4), (w, 4), (n, 4)]
    yield 'cross_reversed', [(s, 4), (w, 4), (n, 4), (e, 4)]
    yield 'cross_cyclic', [(w, 4), (s, 4), (e, 4), (n, 4)]
    yield 't_opposite_dominant', [(e, 4), (n, 3), (w, 4)]
    yield 't_two_class_groups', [(e, 3), (n, 4), (w, 4)]
    yield 'cross_mixed', [(e, 0), (n, 4), (w, 3), (s, 6)]
    yield 'y_mixed', [(e, 4), ((-50, 86.60254037844386, 0), 3), ((-50, -86.60254037844386, 0), 6)]

    yield 'two_right90', [(n, 4), (e, 4)]
    yield 'two_left90', [(n, 4), (w, 4)]
    yield 'two_right90_permuted', [(e, 4), (n, 4)]
    yield 'two_straight', [(n, 4), (s, 4)]
    yield 'two_oblique', [(n, 4), ((86.60254037844386, -50, 0), 4)]
    yield 'two_mixed', [(n, 3), (e, 4)]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('pathfinder', type=Path)
    parser.add_argument('resources', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=False)
    elf = SavedELF(args.pathfinder, PATHFINDER_SHA256)
    profile = geometry_profile((args.resources / 'kdk.xml').read_bytes(), 'kdk.xml')
    results = {}
    for name, roads in audit_scenes():
        scene = build(elf, profile, roads)
        scene['checks'] = mesh_checks(scene['meshes'])
        results[name] = scene
        gc.collect()
    reference = args.output / 'native.json'
    reference.write_text(json.dumps({'sha256': elf.sha256, 'fixtures': results}, indent=2) + '\n')
    result = verify(args.resources.resolve(), reference, args.output.resolve() / 'c')
    print(len(result['fixtures']), 'Crossing scenes match native contours, class, cuts and colored triangles')


if __name__ == '__main__':
    main()
