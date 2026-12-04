#!/usr/bin/env python3
"""Saved ARM road meshes from sampled planar axes and original KDX settings.

Both terminal Crossings are empty. Offset, native cached-road builder, border
bands, triangulation and mesh merging execute in local Unicorn. Axis samples
are synthetic; this does not recover the stock choice of a turn radius.
"""
import argparse
import gc
import json
import math
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.emulate_p5092_kdk_geometry import OFFSET_AXIS
from tools.firmware.emulate_p5092_kdk_crossing import (
    CROSSING_VTABLE, GRAPH, OBJECT, OUTPUT, PROVIDERS,
)
from tools.firmware.emulate_p5092_kdk_road import configure, road_width, float_word, fixtures as road_fixtures
from tools.firmware.emulate_p5092_kdk_intersection import (
    IntersectionMachine, install_native_road_objects, ROAD_GET_MESH, read_mesh, mesh_checks,
)
from tools.firmware.emulate_p5092_kdk_input import PATHFINDER_SHA256
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.inspect_p5092_stock_rgi import geometry_profile


def build(elf, profile, axis, road_class=4):
    machine = IntersectionMachine(elf)
    configure(machine, profile, road_class, 1, False, 3)
    machine.words(OBJECT, CROSSING_VTABLE)
    machine.words(OBJECT + 0xC, GRAPH)
    provider = PROVIDERS
    axis_address = provider + 0x20
    machine.point_array(axis_address, axis)
    widths = {border: road_width(machine, bool(border)) for border in (0, 1)}
    sides = {}
    for direction in (0, 1):
        for border in (0, 1):
            address = provider + 0x80 + 0x40 * (direction * 2 + border)
            machine.point_array(address, [])
            distance = (-1 if direction else 1) * widths[border] / 2
            machine.invoke(OFFSET_AXIS, (axis_address, address, float_word(distance), 0))
            sides[direction, border] = address
    machine.providers[provider] = {'axis': axis_address, 'sides': sides, 'widths': widths}
    original_sides = [machine.point_values(sides[d, b]) for d, b in ((1, 0), (0, 0), (1, 1), (0, 1))]
    # Reuse the reviewed native road object/cache layout. Its two empty
    # Crossings return zero cuts through the actual native cut accessor.
    source = {'id': 1, 'class': road_class}
    native = install_native_road_objects(machine, [source])[0]
    machine.point_array(OUTPUT, [])
    machine.current_road = 1
    machine.invoke(ROAD_GET_MESH, (native, OUTPUT))
    pointer, count = machine.read_words(OUTPUT + 8, 2)
    if not 0 < count <= 3:
        raise ValueError('Unexpected native curved road mesh count')
    meshes = [read_mesh(machine, machine.read_words(pointer + 4 * i, 1)[0]) for i in range(count)]
    if any(any(cut['fractions']) for cut in machine.trim_trace):
        raise ValueError('Empty terminal Crossing produced nonzero cuts')
    return {'axis': axis, 'class': road_class, 'lanes': 3, 'meshes': meshes,
            'sides': original_sides,
            'checks': mesh_checks(meshes), 'steps': machine.steps}


def fixtures():
    original = {name: axis for name, axis, _ in road_fixtures()}
    for name in ('straight', 'right90', 'left90'):
        yield name, original[name], 4
    yield 'right90_motorway', original['right90'], 0
    yield 'left90_footway', original['left90'], 6
    axis = original['right90']
    yield 'right90_rotated', [(-y + 20, x - 15, z) for x, y, z in axis], 4
    yield 'right90_reverse', list(reversed(axis)), 4
    # Smooth S, including a change in curvature. No radius is inferred by C.
    axis = [(x, 10 * math.sin(x * math.pi / 100), 0) for x in range(0, 201, 10)]
    yield 's_curve', axis, 4


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('pathfinder', type=Path)
    parser.add_argument('kdx', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=False)
    elf = SavedELF(args.pathfinder, PATHFINDER_SHA256)
    profile = geometry_profile(args.kdx.read_bytes(), args.kdx.name)
    results = {}
    for name, axis, road_class in fixtures():
        results[name] = build(elf, profile, axis, road_class)
        print(name, sum(len(m['indices']) // 3 for m in results[name]['meshes']), 'native triangles')
        gc.collect()
    (args.output / 'curves.json').write_text(json.dumps({'sha256': elf.sha256, 'fixtures': results}, indent=2) + '\n')


if __name__ == '__main__':
    main()
