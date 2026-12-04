#!/usr/bin/env python3
"""Run saved P5092 road width, offset and strip builders on synthetic roads.

Firmware geometry executes only in local Unicorn. Strings, guard bookkeeping,
allocation and C math are mocked; neither a PSF nor a stock process is started.
"""
import argparse
from collections import Counter
import json
import math
from pathlib import Path
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.emulate_p5092_kdk_geometry import GeometryMachine, OFFSET_AXIS, MAX_ARRAY_ITEMS, STRING_INIT
from tools.firmware.emulate_p5092_kdk_input import PATHFINDER_SHA256, STACK, OBJECT, INPUT, OUTPUT
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.inspect_p5092_stock_rgi import geometry_profile

WIDTH = 0xAE3D64
BUILD_ROAD = 0xAE4E08
STRING_COPY = 0x6F038
STRING_SIZE = 0x6F0B0
STRING_FROM_C = 0x6F734
STRING_ASSIGN = 0x6F6F8
STRING_DESTROY = 0x6FE60
GUARD_ACQUIRE = 0x6F284
GUARD_RELEASE = 0x70838
ATEXIT = 0x6F014
CONFIG = INPUT + 0x400
EDGE = INPUT + 0xA00
AXIS = INPUT + 0xB00
LEFT = INPUT + 0xC00
RIGHT = INPUT + 0xD00
CONFIG_SCALE = 4
CONFIG_LANE_WIDTH = 0xC
CONFIG_BORDER_WIDTH = 0xE8
CONFIG_CONSIDER_LANES = 0x50
CONFIG_ROAD_COLOR = 0x177
CONFIG_ROAD_FADED_COLOR = 0x1AA
CONFIG_BORDER_COLOR = 0x1DD
CONFIG_BORDER_FADED_COLOR = 0x210
EDGE_LANES = 0x10
EDGE_CLASS = 0x30
MESH_POSITIONS = 0x48
MESH_INDICES = 0x28
MESH_NORMALS = 0x9C
MESH_UVS = 0x64
MESH_COLOR = 0xB0
MESH_TEXTURE = 0x100
POINT_BYTES = struct.calcsize('<fff')
MESH_WIDE_INDICES = 0x3C
TRIANGULATE_STRIP = 0xEA6C30
CLASSES = ('Motorway', 'Dualcarriageway', 'Expressway', 'CountryRoad', 'UrbanRoad', 'Pedestrianzone', 'Footway')
PINNED_WORDS = {
    WIDTH: 0xE92D41F0,
    0xAE3D84: 0xE5D03050,
    0xAE3DB0: 0xEDD08A03,
    0xAE3E30: 0xEDD07A00,
    BUILD_ROAD: 0xE92D4FF0,
    0xAE4E3C: 0x02811FA7,
    0xAE52AC: 0xE28D003C,
    0xAE52BC: 0xE59D303C,
    0xAE52F8: 0xEB0F064C,
    0xEB0848: 0xE3510010,
    0xEB0668: 0xE3510006,
}


def float_word(value):
    return struct.unpack('<I', struct.pack('<f', value))[0]


class RoadMachine(GeometryMachine):
    def __init__(self, elf):
        super().__init__(elf)
        self.strings = {}
        self.native_calls = Counter()
        self.mocks.update({
            STRING_INIT: self.string_init, STRING_COPY: self.string_copy, STRING_SIZE: self.string_size,
            STRING_FROM_C: self.string_from_c, STRING_ASSIGN: self.string_copy,
            STRING_DESTROY: lambda: self.ret(),
            GUARD_ACQUIRE: lambda: self.ret(1), GUARD_RELEASE: self.guard_release,
            ATEXIT: lambda: self.ret(),
        })

    def audit(self, uc, address, size, unused):
        super().audit(uc, address, size, unused)
        if address in (WIDTH, OFFSET_AXIS, BUILD_ROAD, TRIANGULATE_STRIP):
            self.native_calls[hex(address)] += 1

    def string_init(self):
        self.strings[self.args()[0]] = ''
        self.ret()

    def string_copy(self):
        target, source, _, _ = self.args()
        self.strings[target] = self.strings[source]
        self.ret(target)

    def string_size(self):
        self.ret(len(self.strings[self.args()[0]]))

    def string_from_c(self):
        target, source, _, _ = self.args()
        raw = bytes(self.u.mem_read(source, 256)).split(b'\0', 1)[0]
        self.strings[target] = raw.decode('ascii')
        self.ret(target)

    def guard_release(self):
        self.words(self.args()[0], 1)
        self.ret()

    def invoke(self, address, args, stack=()):
        self.words(STACK, *stack)
        self.execute(address, *args)
        return self.u.reg_read(self.regs[0])

    def point_values(self, address):
        pointer, count = self.read_words(address + 8, 2)
        if count > MAX_ARRAY_ITEMS:
            raise ValueError('Native point array too large')
        return [list(p) for p in struct.iter_unpack('<fff', self.u.mem_read(pointer, count * POINT_BYTES))] if count else []

    def mesh_array(self, mesh, offset, format_code):
        pointer, count = self.read_words(mesh + offset, 2)
        if count > MAX_ARRAY_ITEMS:
            raise ValueError('Native mesh array too large')
        stride = struct.calcsize('<' + format_code)
        return list(struct.unpack('<' + str(count) + format_code, self.u.mem_read(pointer, count * stride))) if count else []


def configure(machine, profile, road_class, scale, consider_lanes, lanes):
    if not 0 <= road_class < len(CLASSES) or not math.isfinite(scale) or scale <= 0 or not isinstance(lanes, int) or lanes < 0:
        raise ValueError('Unsupported synthetic road parameters')
    settings = profile['settings']
    machine.words(OBJECT + 8, CONFIG)
    machine.floats(CONFIG + CONFIG_SCALE, scale)
    for offset, name in ((CONFIG_LANE_WIDTH, 'LaneWidth'), (CONFIG_BORDER_WIDTH, 'BorderMarkingWidth')):
        values = list(map(float, settings[name]['value'].split()))
        if len(values) != len(CLASSES):
            raise ValueError('Unsupported road width table')
        machine.floats(CONFIG + offset, *values)
    machine.u.mem_write(CONFIG + CONFIG_CONSIDER_LANES, bytes([consider_lanes]))
    for offset, name in ((CONFIG_ROAD_COLOR, 'RoadColor'), (CONFIG_ROAD_FADED_COLOR, 'RoadColorFaded'),
                         (CONFIG_BORDER_COLOR, 'BorderMarkingColor'), (CONFIG_BORDER_FADED_COLOR, 'BorderMarkingColorFaded')):
        colors = settings[name]['value'].split()
        if len(colors) != len(CLASSES):
            raise ValueError('Unsupported road color table')
        for index, color in enumerate(colors):
            rgb = int(color, 16).to_bytes(3, 'big')
            machine.u.mem_write(CONFIG + offset + index * 3, rgb[::-1])
    machine.words(EDGE + EDGE_CLASS, road_class)
    machine.words(EDGE + EDGE_LANES, lanes)


def road_width(machine, border=False):
    bits = machine.invoke(WIDTH, (CONFIG, EDGE, int(border)))
    return struct.unpack('<f', struct.pack('<I', bits))[0]


def build(elf, profile, axis, road_class=4, scale=1, consider_lanes=False, lanes=3, border=False):
    machine = RoadMachine(elf)
    configure(machine, profile, road_class, scale, consider_lanes, lanes)
    width = road_width(machine, border)
    machine.point_array(AXIS, axis)
    for address, distance in ((LEFT, -width / 2), (RIGHT, width / 2)):
        machine.point_array(address, [])
        machine.invoke(OFFSET_AXIS, (AXIS, address, float_word(distance), 0))
    machine.point_array(OUTPUT, [])  # Pointer array has the same empty storage ABI.
    machine.invoke(BUILD_ROAD, (OBJECT, OUTPUT, EDGE, LEFT), (RIGHT, float_word(width), float_word(1), 0))
    if machine.read_words(OUTPUT + 0xC, 1) != (1,):
        raise ValueError('Road factory did not append exactly one mesh')
    mesh = machine.read_words(machine.read_words(OUTPUT + 8, 1)[0], 1)[0]
    if machine.u.mem_read(mesh + MESH_WIDE_INDICES, 1) != b'\0':
        raise ValueError('Unexpected 32-bit road indices')
    positions = machine.mesh_array(mesh, MESH_POSITIONS, 'f')
    normals = machine.mesh_array(mesh, MESH_NORMALS, 'f')
    indices = machine.mesh_array(mesh, MESH_INDICES, 'H')
    uvs = machine.mesh_array(mesh, MESH_UVS, 'f')
    if not positions or len(positions) % 3 or len(normals) != len(positions) or not indices or len(indices) % 3 or max(indices) >= len(positions) // 3:
        raise ValueError('Invalid native road mesh')
    vertices = [positions[i:i + 3] for i in range(0, len(positions), 3)]
    if not all(math.isfinite(x) for x in positions + normals + uvs):
        raise ValueError('Nonfinite native road mesh')
    return {'axis': axis, 'class': CLASSES[road_class], 'scale': scale,
            'consider_lanes': consider_lanes, 'lanes': lanes, 'border': border,
            'width': width, 'left': machine.point_values(LEFT), 'right': machine.point_values(RIGHT),
            'vertices': vertices, 'normals': [normals[i:i + 3] for i in range(0, len(normals), 3)],
            'indices': indices, 'uvs': uvs,
            'color_bgr': list(machine.u.mem_read(mesh + MESH_COLOR, 3)),
            'texture': machine.strings[mesh + MESH_TEXTURE],
            'bounds': [[min(v[i] for v in vertices), max(v[i] for v in vertices)] for i in range(3)],
            'steps': machine.steps, 'native_calls': dict(machine.native_calls), 'mock_calls': {hex(a): n for a, n in Counter(machine.mock_calls).items()}}


def fixtures():
    straight = [(0, 0, 0), (0, 100, 0)]
    yield 'straight', straight, {}
    yield 'border', straight, {'border': True}
    yield 'scale07', straight, {'scale': 0.7}
    yield 'three_lanes', straight, {'consider_lanes': True}
    yield 'lane_count_ignored', straight, {'lanes': 8}
    sharp = [(0, 0, 0), (0, 50, 0), (60, 50, 0)]
    yield 'sharp90', sharp, {}
    yield 'sharp90_border', sharp, {'border': True}
    yield 'sharp_left90', [(0, 0, 0), (0, 50, 0), (-60, 50, 0)], {}
    for name, sign in (('right90', 1), ('left90', -1)):
        axis = [(0, 0, 0), (0, 40, 0)]
        axis += [(sign * 30 * (1 - math.cos(i * math.pi / 24)), 40 + 30 * math.sin(i * math.pi / 24), 0) for i in range(1, 13)]
        axis.append((sign * 65, 70, 0))
        yield name, axis, {}
        yield name + '_border', axis, {'border': True}


def check_reference(results):
    """Independent numeric baselines and planar coverage/winding invariants."""
    widths = {'straight': 11, 'border': 17, 'scale07': 7.7,
              'three_lanes': 34, 'lane_count_ignored': 11,
              'right90': 11, 'left90': 11, 'right90_border': 17, 'left90_border': 17,
              'sharp90': 11, 'sharp90_border': 17, 'sharp_left90': 11}
    for name, result in results.items():
        if name == 'sharp90_border':
            expected_vertices, expected_triangles = 6, 4
        elif name.startswith('sharp'):
            expected_vertices, expected_triangles = 7, 5
        elif '90' in name:
            expected_vertices, expected_triangles = 30, 28
        else:
            expected_vertices, expected_triangles = 4, 2
        if (len(result['vertices']), len(result['indices']) // 3) != (expected_vertices, expected_triangles):
            raise ValueError('Changed native road mesh size: ' + name)
        if not math.isclose(result['width'], widths[name], abs_tol=1e-5):
            raise ValueError('Changed native road width: ' + name)
        if result['texture'] or result['uvs']:
            raise ValueError('Ordinary road fixture unexpectedly textured')
        if any(abs(n[0]) > 1e-6 or abs(n[1]) > 1e-6 or abs(n[2] - 1) > 1e-6 for n in result['normals']):
            raise ValueError('Changed native road normals')
        area = 0.0
        for at in range(0, len(result['indices']), 3):
            a, b, c = [result['vertices'][i] for i in result['indices'][at:at + 3]]
            triangle_area = ((b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0])) / 2
            if triangle_area <= 0:
                raise ValueError('Degenerate or reversed road face')
            area += triangle_area
        polygon = result['left'] + list(reversed(result['right']))
        contour_area = abs(sum(p[0] * q[1] - q[0] * p[1] for p, q in zip(polygon, polygon[1:] + polygon[:1]))) / 2
        if not math.isclose(area, contour_area, abs_tol=1e-4):
            raise ValueError('Strip area differs from input boundary')
        result['checks'] = {'triangle_area': area, 'boundary_area': contour_area}
        expected_color = [80] * 3
        if result['color_bgr'] != expected_color:
            raise ValueError('Unexpected road profile color')
    if results['straight']['vertices'] != [[5.5, 0, 0], [5.5, 100, 0], [-5.5, 0, 0], [-5.5, 100, 0]]:
        raise ValueError('Changed straight native vertices')
    if results['sharp90']['left'] != [[-5.5, 0, 0], [-5.5, 50, 0], [-5.5, 55.5, 0], [60, 55.5, 0]] or results['sharp90']['right'] != [[5.5, 0, 0], [5.5, 44.5, 0], [60, 44.5, 0]]:
        raise ValueError('Changed asymmetric sharp corner sides')
    if results['straight']['indices'] != [2, 1, 3, 2, 0, 1]:
        raise ValueError('Changed straight native triangulation')
    if results['straight']['vertices'] != results['lane_count_ignored']['vertices']:
        raise ValueError('Inactive lane count changes road geometry')
    for right_name, left_name in (('right90', 'left90'), ('sharp90', 'sharp_left90')):
        right = sorted((-p[0], p[1], p[2]) for p in results[right_name]['vertices'])
        left = sorted(tuple(p) for p in results[left_name]['vertices'])
        if len(right) != len(left) or not all(math.isclose(a, b, abs_tol=1e-5) for p, q in zip(right, left) for a, b in zip(p, q)):
            raise ValueError('Native road mirror mismatch')


def export_obj(path, result):
    lines = ['# Native P5092 road strip on a synthetic axis, original Z-up coordinates.']
    lines += ['v %.9g %.9g %.9g' % tuple(point) for point in result['vertices']]
    lines += ['vn %.9g %.9g %.9g' % tuple(point) for point in result['normals']]
    for a, b, c in zip(*[iter(result['indices'])] * 3):
        lines.append(f'f {a+1}//{a+1} {b+1}//{b+1} {c+1}//{c+1}')
    path.write_text('\n'.join(lines) + '\n')


def export_overview(path, results):
    """Orthographic geometry inspection, not the stock camera/material pipeline."""
    lines = ['<svg xmlns="http://www.w3.org/2000/svg" width="960" height="380" viewBox="0 0 960 380">',
             '<rect width="960" height="380" fill="#20242a"/>',
             '<g fill="#eeeeee" font-family="sans-serif"><text x="20" y="27" font-size="18">Native KDK strips / original road color</text>',
             '<text x="20" y="50" font-size="12">Synthetic axes; widened strips include border width, but are not the separate native border bands.</text></g>']
    for column, (name, border) in enumerate((('straight', 'border'), ('sharp90', 'sharp90_border'), ('right90', 'right90_border'))):
        base = results[border]
        cx = sum(base['bounds'][0]) / 2
        cy = sum(base['bounds'][1]) / 2
        span = max(b - a for a, b in base['bounds'][:2])
        scale = 230 / span
        def project(point):
            return (160 + 320 * column + (point[0] - cx) * scale, 205 - (point[1] - cy) * scale)
        lines.append('<text x="%d" y="355" fill="#eeeeee" font-family="sans-serif" font-size="14">%s / strip widths 11 and 17</text>' % (20 + 320 * column, name))
        for result in (base, results[name]):
            color = '#%02x%02x%02x' % tuple(reversed(result['color_bgr']))
            for at in range(0, len(result['indices']), 3):
                points = [project(result['vertices'][i]) for i in result['indices'][at:at + 3]]
                coords = ' '.join('%.3f,%.3f' % p for p in points)
                lines.append('<polygon points="%s" fill="%s" stroke="#999999" stroke-width="0.5"/>' % (coords, color))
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
            raise ValueError('Changed road instruction at %#x' % address)
    profile = geometry_profile(args.kdx.read_bytes(), args.kdx.name)
    results = {name: build(elf, profile, axis, **parameters) for name, axis, parameters in fixtures()}
    check_reference(results)
    widths_by_class = []
    for index, lane_width in enumerate((18, 16, 14, 12, 11, 5, 4.5)):
        machine = RoadMachine(elf)
        configure(machine, profile, index, 1, False, 8)
        width = road_width(machine)
        border_width = road_width(machine, True)
        expected_border = (26, 23.2, 20.4, 18.2, 17, 8.2, 7.5)[index]
        if not math.isclose(width, lane_width, abs_tol=1e-5) or not math.isclose(border_width, expected_border, abs_tol=1e-5):
            raise ValueError('Changed native class width table')
        widths_by_class.append({'class': CLASSES[index], 'width': width, 'width_with_border': border_width})
    args.output.mkdir(parents=True, exist_ok=False)
    export_overview(args.output / 'overview.svg', results)
    for name, result in results.items():
        export_obj(args.output / (name + '.obj'), result)
        print(name, result['width'], len(result['vertices']), len(result['indices']) // 3, result['color_bgr'], result['texture'])
    print('Native road numeric reference checks passed')
    (args.output / 'road.json').write_text(json.dumps({'sha256': elf.sha256, 'profile': profile,
        'scope': 'Native width/offset/strip only; synthetic road axes and runtime settings, no junction connection builder, PSF, GPU or stock camera.',
        'widths_by_class': widths_by_class, 'fixtures': results}, indent=2) + '\n')


if __name__ == '__main__':
    main()
