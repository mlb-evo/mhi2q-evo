#!/usr/bin/env python3
"""Execute saved P5092 Crossing contour preparation and central mesh locally.

Synthetic roads provide native-offset side paths through explicit callbacks.
Native Crossing preparation, sorting, side intersections and fan construction
execute in Unicorn; no PSF, head unit, process injection or GPU is involved.
"""
import argparse
from collections import Counter
import json
import math
from pathlib import Path
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.emulate_p5092_kdk_input import MEMORY, OBJECT, OUTPUT, PATHFINDER_SHA256
from tools.firmware.emulate_p5092_kdk_geometry import OFFSET_AXIS
from tools.firmware.emulate_p5092_kdk_road import (
    RoadMachine, configure, road_width, float_word,
    MESH_POSITIONS, MESH_NORMALS, MESH_INDICES, MESH_WIDE_INDICES, MESH_COLOR,
)
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.inspect_p5092_stock_rgi import geometry_profile

PREPARE = 0xAE20E4
GET_MESH = 0xADEDD8
GET_ANGLE = 0xADE6E4
COPY_SIDES = 0xAE0AE4
JOIN_PAIR = 0xAE10D8
FAN = 0xEA4A0C
GRAPH_CONNECTED = 0xACB758
CLASSIFY_CTOR = 0x6FDAC
CLASSIFY_DTOR = 0x705A4
ATAN2 = 0x6F0A4
ATAN2F = 0x7070C
GET_METADATA = 0xACD998
RECORDS = MEMORY + 0x4000
PROVIDERS = MEMORY + 0x300000
GRAPH = MEMORY + 0x7000
GRAPH_RECORDS = MEMORY + 0x310000
PROVIDER_VTABLE = MEMORY + 0xC000
CALLBACK_SHAPE = MEMORY + 0xD000
CALLBACK_SIDE = MEMORY + 0xD004
CALLBACK_WIDTH = MEMORY + 0xD008
CALLBACK_BUSY = MEMORY + 0xD00C
CROSSING_VTABLE = 0x171FB78
RECORD_BYTES = 0x9C
GRAPH_RECORD_BYTES = 0x94
PROVIDER_BYTES = 0x400
RECORD_ID = 0x34
RECORD_DIRECTION = 0x38
RECORD_ANGLE = 0x3C
RECORD_PROVIDER = 0x54
RECORD_OUTLINE = 0x58
RECORD_FILL = 0x78
ARRAY_DATA = 8
ARRAY_COUNT = 0xC
PREPARE_SUCCESS = 0
PREPARE_MISSING_CONNECTION = 2
MAX_ROADS = 20
NO_NEIGHBOR = 0xFFFFFFFF
ALLOCATION_POISON = 0xA5
PINNED_WORDS = {
    PREPARE: 0xE92D4FF0,
    GET_MESH: 0xE92D4FF0,
    JOIN_PAIR: 0xE92D4FF0,
    0xAE2674: 0xE1A01008,
    0xAE26B8: 0xEBFFACB6,
    0xAE25C8: 0xEBFFFAC2,
    0xAE2A80: 0xEBFFF994,
    0xADF1B0: 0xEB0F1615,
    FAN: 0xE92D41F0,
    0xEA4A18: 0xEB0021D9,
    0xEA4A38: 0xEBFFF6DC,
    0xEA4A5C: 0xEBFFF544,
}
NATIVE_ENTRIES = (PREPARE, GET_MESH, GET_ANGLE, COPY_SIDES, JOIN_PAIR,
                  FAN, GRAPH_CONNECTED, 0xE9FCE0, 0xAE4814, 0xACC980, 0x1478310)


class CrossingMachine(RoadMachine):
    def __init__(self, elf):
        super().__init__(elf)
        self.u.mem_map(PROVIDERS, 0x20000)
        self.crossing_calls = Counter()
        self.providers = {}
        self.metadata = {}
        self.mocks.update({
            CLASSIFY_CTOR: lambda: self.ret(), CLASSIFY_DTOR: lambda: self.ret(),
            ATAN2: self.atan2_double, ATAN2F: self.atan2_float,
            GET_METADATA: self.get_metadata,
            CALLBACK_SHAPE: self.get_shape, CALLBACK_SIDE: self.get_side,
            CALLBACK_WIDTH: self.get_width, CALLBACK_BUSY: self.get_busy,
        })

    def allocate(self):
        size = self.args()[0]
        super().allocate()
        self.u.mem_write(self.u.reg_read(self.regs[0]), bytes([ALLOCATION_POISON]) * size)

    def audit(self, uc, address, size, unused):
        super().audit(uc, address, size, unused)
        if address in NATIVE_ENTRIES:
            self.crossing_calls[hex(address)] += 1

    def atan2_double(self):
        a, b, c, d = self.args()
        y = struct.unpack('<d', struct.pack('<II', a, b))[0]
        x = struct.unpack('<d', struct.pack('<II', c, d))[0]
        lo, hi = struct.unpack('<II', struct.pack('<d', math.atan2(y, x)))
        self.u.reg_write(self.regs[1], hi)
        self.ret(lo)

    def atan2_float(self):
        y, x = [struct.unpack('<f', struct.pack('<I', v))[0] for v in self.args()[:2]]
        self.ret(float_word(math.atan2(y, x)))

    def get_metadata(self):
        graph, edge_id, _, _ = self.args()
        if graph != GRAPH or edge_id not in self.metadata:
            raise ValueError('Unexpected synthetic edge metadata query')
        self.ret(self.metadata[edge_id])

    def get_shape(self):
        self.ret(self.providers[self.args()[0]]['axis'])

    def get_side(self):
        provider, direction, border, _ = self.args()
        self.ret(self.providers[provider]['sides'][direction, border])

    def get_width(self):
        provider, border, _, _ = self.args()
        self.ret(float_word(self.providers[provider]['widths'][border]))

    def get_busy(self):
        if self.args()[0] not in self.providers:
            raise ValueError('Unexpected provider status query')
        self.ret(0)


def initialize(machine, profile, roads):
    return initialize_paths(machine, profile, [([(0, 0, 0), end], road_class)
                                              for end, road_class in roads])


def initialize_paths(machine, profile, roads):
    if not 2 <= len(roads) <= MAX_ROADS:
        raise ValueError('Unsupported number of synthetic roads')
    configure(machine, profile, 4, 1, False, 3)
    machine.words(OBJECT, CROSSING_VTABLE)
    machine.words(OBJECT + 0xC, GRAPH)
    machine.words(OBJECT + 0x18, RECORDS, len(roads), len(roads), 0)
    machine.floats(OBJECT + 0x98, 0)
    machine.words(GRAPH + 0x30, GRAPH_RECORDS)
    # Native graph walk sees no chain to another edge. No graph algorithm mock.
    for index in range(len(roads) + 1):
        machine.words(GRAPH_RECORDS + index * GRAPH_RECORD_BYTES + 0x54,
                      NO_NEIGHBOR, 0, NO_NEIGHBOR, 0)
    machine.words(PROVIDER_VTABLE + 0x24, CALLBACK_SIDE, CALLBACK_WIDTH)
    machine.words(PROVIDER_VTABLE + 0x34, CALLBACK_SHAPE)
    machine.words(PROVIDER_VTABLE + 0x68, CALLBACK_BUSY)
    sources = []
    for index, (points, road_class) in enumerate(roads):
        configure(machine, profile, road_class, 1, False, 3)
        widths = {border: road_width(machine, bool(border)) for border in (0, 1)}
        record = RECORDS + index * RECORD_BYTES
        provider = PROVIDERS + index * PROVIDER_BYTES
        axis = provider + 0x20
        machine.words(provider, PROVIDER_VTABLE)
        machine.point_array(axis, points)
        sides = {}
        for direction in (0, 1):
            for border in (0, 1):
                address = provider + 0x80 + 0x40 * (direction * 2 + border)
                machine.point_array(address, [])
                distance = (-1 if direction else 1) * widths[border] / 2
                machine.invoke(OFFSET_AXIS, (axis, address, float_word(distance), 0))
                sides[direction, border] = address
        machine.providers[provider] = {'axis': axis, 'sides': sides, 'widths': widths}
        edge_id = index + 1
        machine.metadata[edge_id] = record
        # Empty embedded metadata list occupies +4..+1f. Clear the geometry
        # helper's cached-length slot at +20, which here belongs to metadata.
        machine.point_array(record + 4, [])
        machine.words(record + 0x20, 0, 0, 0, 0)
        machine.words(record + 0x30, road_class, edge_id)
        machine.u.mem_write(record + RECORD_DIRECTION, b'\1')
        machine.floats(record + RECORD_ANGLE, -1)
        machine.words(record + RECORD_PROVIDER, provider)
        for offset in (RECORD_OUTLINE, RECORD_FILL):
            machine.point_array(record + offset, [])
        sources.append({'id': edge_id, 'class': road_class, 'end': points[-1], 'axis': points,
                        'width': widths[0], 'width_with_border': widths[1],
                        'sides': {f'{d},{b}': machine.point_values(a) for (d, b), a in sides.items()}})
    return sources


def read_mesh(machine, mesh):
    if machine.u.mem_read(mesh + MESH_WIDE_INDICES, 1) != b'\0':
        raise ValueError('Unsupported wide Crossing indices')
    positions = machine.mesh_array(mesh, MESH_POSITIONS, 'f')
    normals = machine.mesh_array(mesh, MESH_NORMALS, 'f')
    indices = machine.mesh_array(mesh, MESH_INDICES, 'H')
    if not positions or len(positions) % 3 or len(normals) != len(positions) or not indices or len(indices) % 3:
        raise ValueError('Invalid Crossing mesh arrays')
    if max(indices) >= len(positions) // 3 or not all(math.isfinite(v) for v in positions + normals):
        raise ValueError('Invalid Crossing mesh values')
    return {'vertices': [positions[i:i + 3] for i in range(0, len(positions), 3)],
            'normals': [normals[i:i + 3] for i in range(0, len(normals), 3)],
            'indices': indices, 'color_bgr': list(machine.u.mem_read(mesh + MESH_COLOR, 3))}


def build(elf, profile, roads):
    machine = CrossingMachine(elf)
    sources = initialize(machine, profile, roads)
    result = machine.invoke(PREPARE, (OBJECT,))
    if result != PREPARE_SUCCESS or machine.u.mem_read(OBJECT + 0x94, 1) != b'\1':
        raise ValueError('Native Crossing preparation rejected fixture: %d' % result)
    prepared = []
    for index in range(len(roads)):
        record = RECORDS + index * RECORD_BYTES
        scalars = struct.unpack('<6f', machine.u.mem_read(record + RECORD_ANGLE, 6 * 4))
        prepared.append({'id': machine.read_words(record + RECORD_ID, 1)[0],
                         'angle': scalars[0], 'parameters_40_to_50': scalars[1:],
                         'outline': machine.point_values(record + RECORD_OUTLINE),
                         'fill': machine.point_values(record + RECORD_FILL)})
    machine.point_array(OUTPUT, [])
    machine.invoke(GET_MESH, (OBJECT, OUTPUT))
    pointer, count = machine.read_words(OUTPUT + ARRAY_DATA, 2)
    if not 0 < count <= len(roads):
        raise ValueError('Unexpected Crossing mesh count')
    meshes = [read_mesh(machine, machine.read_words(pointer + index * 4, 1)[0]) for index in range(count)]
    return {'roads': sources, 'prepared': prepared, 'meshes': meshes,
            'prepare_return': result, 'steps': machine.steps,
            'native_calls': {**dict(machine.native_calls), **dict(machine.crossing_calls)},
            'mock_calls': {hex(address): count for address, count in Counter(machine.mock_calls).items()}}


def fixtures():
    east, north, west, south = (100, 0, 0), (0, 100, 0), (-100, 0, 0), (0, -100, 0)
    yield 't', [(east, 4), (north, 4), (west, 4)]
    yield 't_permuted', [(west, 4), (north, 4), (east, 4)]
    yield 't_long', [((200, 0, 0), 4), ((0, 200, 0), 4), ((-200, 0, 0), 4)]
    yield 't_rotated', [(north, 4), (west, 4), (south, 4)]
    yield 'cross', [(east, 4), (north, 4), (west, 4), (south, 4)]
    yield 't_mixed_widths', [(east, 4), (north, 3), (west, 6)]
    yield 'y', [(east, 4), ((-50, 50 * math.sqrt(3), 0), 4), ((-50, -50 * math.sqrt(3), 0), 4)]


def check_reference(results):
    references = {
        't': (4, 4, 3, 60.5), 't_permuted': (4, 4, 3, 60.5),
        't_long': (4, 4, 3, 60.5), 't_rotated': (4, 4, 3, 60.5),
        'cross': (4, 4, 2, 121), 't_mixed_widths': (4, 4, 2, 46.5),
        'y': (3, 2, 1, 52.3945369720459),
    }
    for name, result in results.items():
        if len(result['meshes']) != 1:
            raise ValueError('Changed native central mesh count')
        mesh = result['meshes'][0]
        area, degenerate = 0.0, 0
        for at in range(0, len(mesh['indices']), 3):
            a, b, c = [mesh['vertices'][i] for i in mesh['indices'][at:at + 3]]
            triangle_area = ((b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0])) / 2
            if abs(triangle_area) < 1e-8:
                degenerate += 1
            elif triangle_area < 0:
                raise ValueError('Reversed native Crossing triangle')
            area += triangle_area
        polygon = mesh['vertices']
        boundary_area = sum(p[0] * q[1] - q[0] * p[1] for p, q in zip(polygon, polygon[1:] + polygon[:1])) / 2
        if not math.isclose(area, boundary_area, abs_tol=1e-5):
            raise ValueError('Crossing fan area differs from boundary')
        count, triangles, degenerate_expected, area_expected = references[name]
        if (len(polygon), len(mesh['indices']) // 3, degenerate) != (count, triangles, degenerate_expected):
            raise ValueError('Changed native Crossing triangulation: ' + name)
        if not math.isclose(area, area_expected, abs_tol=1e-5):
            raise ValueError('Changed native Crossing area: ' + name)
        if mesh['normals'] != [[0, 0, 1]] * len(polygon):
            raise ValueError('Changed native Crossing normals')
        expected_color = [90] * 3 if name == 't_mixed_widths' else [80] * 3
        if mesh['color_bgr'] != expected_color:
            raise ValueError('Changed central insert color')
        for entry, calls in ((JOIN_PAIR, len(result['roads']) * 2), (FAN, 1)):
            if result['native_calls'].get(hex(entry)) != calls:
                raise ValueError('Missing native Crossing stage')
        mesh['checks'] = {'area': area, 'degenerate_triangles': degenerate,
                          'nondegenerate_triangles': len(mesh['indices']) // 3 - degenerate}
    reference = results['t']['meshes'][0]
    if reference['vertices'] != [[5.5, 5.5, 0], [-5.5, 5.5, 0], [0, -5.5, 0], [0, -5.5, 0]]:
        raise ValueError('Changed literal T insert vertices')
    if reference['indices'] != [0, 0, 0, 0, 0, 0, 0, 1, 2, 0, 2, 3]:
        raise ValueError('Changed literal T fan indices')
    for name in ('t_permuted', 't_long'):
        if sorted(reference['vertices']) != sorted(results[name]['meshes'][0]['vertices']):
            raise ValueError('T insert changed under permutation/axis extension')
    rotated = sorted([-p[1], p[0], p[2]] for p in reference['vertices'])
    if rotated != sorted(results['t_rotated']['meshes'][0]['vertices']):
        raise ValueError('T insert rotation mismatch')
    if [p['id'] for p in results['t_permuted']['prepared']] != [3, 2, 1]:
        raise ValueError('Native angular reordering changed')
    for short, long in zip(results['t']['prepared'], results['t_long']['prepared']):
        for a, b in zip(short['parameters_40_to_50'], long['parameters_40_to_50']):
            if not math.isclose(a, 2 * b, abs_tol=1e-6):
                raise ValueError('Parameters are not normalized by road length')


def check_missing_provider(elf, profile):
    machine = CrossingMachine(elf)
    initialize(machine, profile, next(fixtures())[1])
    machine.words(RECORDS + RECORD_PROVIDER, 0)
    result = machine.invoke(PREPARE, (OBJECT,))
    if result != PREPARE_MISSING_CONNECTION or machine.u.mem_read(OBJECT + 0x94, 1) != b'\0' or machine.crossing_calls[hex(JOIN_PAIR)]:
        raise ValueError('Native missing-connection check changed')
    return {'prepare_return': result, 'valid': False, 'pair_join_calls': 0}


def export_obj(path, mesh):
    lines = ['# Native P5092 mesh on synthetic inputs; original Z-up coordinates.']
    lines += ['v %.9g %.9g %.9g' % tuple(p) for p in mesh['vertices']]
    lines += ['vn %.9g %.9g %.9g' % tuple(p) for p in mesh['normals']]
    for a, b, c in zip(*[iter(mesh['indices'])] * 3):
        lines.append(f'f {a+1}//{a+1} {b+1}//{b+1} {c+1}//{c+1}')
    path.write_text('\n'.join(lines) + '\n')


def export_overview(path, results):
    names = ('t', 'cross', 'y', 't_rotated', 't_mixed_widths', 't_permuted')
    lines = ['<svg xmlns="http://www.w3.org/2000/svg" width="960" height="640" viewBox="0 0 960 640">',
             '<rect width="960" height="640" fill="#20242a"/>',
             '<g fill="#eeeeee" font-family="sans-serif"><text x="20" y="25" font-size="17">Native KDK Crossing: central inserts and contour points</text>',
             '<text x="20" y="47" font-size="12">Synthetic road axes (dashed); native outer contours (cyan); native mesh with original KDX color (grey).</text>',
             '<text x="20" y="66" font-size="12">Approach road surfaces, stock camera and materials are not shown.</text></g>']
    for index, name in enumerate(names):
        cx, cy = 160 + (index % 3) * 320, 195 + (index // 3) * 275
        def project(point):
            return (cx + point[0] * 6, cy - point[1] * 6)
        result = results[name]
        for road in result['roads']:
            x, y, _ = road['end']
            scale = 18 / math.hypot(x, y)
            p = project((x * scale, y * scale, 0))
            lines.append('<path d="M %g,%g L %g,%g" stroke="#b47878" stroke-dasharray="4,4" fill="none"/>' % (cx, cy, *p))
        for mesh in result['meshes']:
            color = '#%02x%02x%02x' % tuple(reversed(mesh['color_bgr']))
            for at in range(0, len(mesh['indices']), 3):
                points = ' '.join('%g,%g' % project(mesh['vertices'][i]) for i in mesh['indices'][at:at + 3])
                lines.append('<polygon points="%s" fill="%s" stroke="#bbbbbb" stroke-width="0.6"/>' % (points, color))
        for road in result['prepared']:
            points = ' '.join('%g,%g' % project(p) for p in road['outline'])
            lines.append('<polyline points="%s" fill="none" stroke="#75bfc5" stroke-width="1"/>' % points)
            for p in road['outline']:
                x, y = project(p)
                lines.append('<circle cx="%g" cy="%g" r="2" fill="#75bfc5"/>' % (x, y))
        mesh = result['meshes'][0]
        label = '%s / area %.3f / %d nondegenerate faces' % (name, mesh['checks']['area'], mesh['checks']['nondegenerate_triangles'])
        lines.append('<text x="%g" y="%g" fill="#eeeeee" font-family="sans-serif" font-size="12">%s</text>' % (cx - 140, cy + 135, label))
    lines.append('</svg>')
    path.write_text('\n'.join(lines) + '\n')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('pathfinder', type=Path)
    parser.add_argument('kdx', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    elf = SavedELF(args.pathfinder, PATHFINDER_SHA256)
    for address, word in PINNED_WORDS.items():
        if elf.word(address) != word:
            raise ValueError('Changed Crossing instruction at %#x' % address)
    profile = geometry_profile(args.kdx.read_bytes(), args.kdx.name)
    results = {name: build(elf, profile, roads) for name, roads in fixtures()}
    check_reference(results)
    rejection = check_missing_provider(elf, profile)
    print('Native Crossing numeric and rejection checks passed')
    args.output.mkdir(parents=True, exist_ok=False)
    export_overview(args.output / 'overview.svg', results)
    for name, result in results.items():
        for index, mesh in enumerate(result['meshes']):
            export_obj(args.output / f'{name}-{index}.obj', mesh)
        print(name, 'meshes', len(result['meshes']),
              'sizes', [(len(m['vertices']), len(m['indices']) // 3) for m in result['meshes']])
    (args.output / 'crossing.json').write_text(json.dumps({
        'sha256': elf.sha256, 'profile': profile, 'fixtures': results,
        'allocation_poison': ALLOCATION_POISON, 'pinned_words': len(PINNED_WORDS), 'missing_provider': rejection,
        'scope': 'Native Crossing contours and central insert only. Synthetic axes, metadata and ready side paths; no PSF, full approach rendering, GPU, stock camera or live renderer integration.'
    }, indent=2) + '\n')


if __name__ == '__main__':
    main()
