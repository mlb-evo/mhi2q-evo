#!/usr/bin/env python3
"""Execute saved P5092 Crossing plus native road approach builders locally.

Exports the central insert, trimmed asphalt and separate border bands, preserving
native buffers and native mesh merging. No PSF, GPU or head-unit execution.
"""
import argparse
from collections import Counter
import json
import math
import struct
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.emulate_p5092_kdk_crossing import (
    CrossingMachine, initialize, initialize_paths, fixtures, read_mesh, export_obj,
    PREPARE, GET_MESH, CROSSING_VTABLE, RECORDS, RECORD_BYTES, RECORD_ID,
    PROVIDERS, PROVIDER_BYTES, GRAPH, GRAPH_RECORDS, GRAPH_RECORD_BYTES,
    MEMORY, OBJECT, OUTPUT, PATHFINDER_SHA256,
)
from tools.firmware.emulate_p5092_kdk_road import CONFIG, float_word
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.inspect_p5092_stock_rgi import geometry_profile

ROAD_VTABLE = 0x171FD98
ROAD_GET_MESH = 0xADC370
GET_CUT_PARAMETER = 0xADE3A4
CROSSING_STYLE_RECORD = 0x39
NO_STYLE_RECORD = 0xFF
TRIM_PATH = 0xEA2730
STRIP = 0xEA6C30
ROAD_FACTORY = 0xAE4E08
FAR_END = MEMORY + 0xA000
PROVIDER_STORAGE_BYTES = PROVIDER_BYTES
ROAD_AXIS = 0x1C
ROAD_LEFT = 0x3C
ROAD_RIGHT = 0x7C
ROAD_METADATA = 0xBC
ROAD_ID = 0xC0
ROAD_FLOATS_C4_C8 = 0xC4
ARRAY_BYTES = 0x20
CUT_RETURN = 0xADE410
TRIM_RETURN = 0xEA27FC
WELD_DECIMALS = 4
AREA_EPSILON = 1E-5
PINNED_WORDS = {
    ROAD_GET_MESH: 0xE92D4FF0,
    GET_CUT_PARAMETER: 0xE92D0070,
    TRIM_PATH: 0xE92D4010,
    0xADC71C: 0xE12FFF3C,
    0xADCF08: 0xEB0F1608,
    0xADCF18: 0xEB0F1604,
    0xADCF28: 0xEB0F1600,
    0xADCF38: 0xEB0F15FC,
    0xADD314: 0xEB001EBB,
    # KDX parser: BorderMarkingColor -> 0x1dd; RoadColorFaded -> 0x1aa.
    0xEB812C: 0xE28A3F77,
    0xEB8130: 0xE2833001,
    0xEB8164: 0xE28A3F6A,
    0xEB8168: 0xE2833002,
}


class IntersectionMachine(CrossingMachine):
    def __init__(self, elf):
        super().__init__(elf)
        self.cut_trace = []
        self.trim_trace = []
        self.current_road = None
        self.pending_cut = None
        self.pending_trim = None

    def audit(self, uc, address, size, unused):
        super().audit(uc, address, size, unused)
        if address in (ROAD_GET_MESH, GET_CUT_PARAMETER, TRIM_PATH, STRIP, ROAD_FACTORY):
            self.crossing_calls[hex(address)] += 1
        if address == GET_CUT_PARAMETER:
            crossing, provider, direction, side = self.args()
            border = self.read_words(self.u.reg_read(self.sp), 1)[0]
            self.pending_cut = {'road': self.current_road, 'terminal': crossing == FAR_END,
                                'direction': direction, 'side': side, 'border': border}
        elif address == CUT_RETURN:
            bits = self.u.reg_read(self.regs[0])
            self.pending_cut['fraction'] = struct.unpack('<f', struct.pack('<I', bits))[0]
            self.cut_trace.append(self.pending_cut)
            self.pending_cut = None
        elif address == TRIM_PATH:
            path, start, end, _ = self.args()
            self.pending_trim = {'road': self.current_road, 'path': path,
                                 'fractions': [struct.unpack('<f', struct.pack('<I', v))[0] for v in (start, end)],
                                 'before': self.point_values(path)}
        elif address == TRIM_RETURN:
            self.pending_trim['after'] = self.point_values(self.pending_trim.pop('path'))
            self.trim_trace.append(self.pending_trim)
            self.pending_trim = None


def install_native_road_objects(machine, sources):
    # An empty terminal Crossing supplies zero cuts through the real accessor.
    machine.words(FAR_END, CROSSING_VTABLE)
    native_roads = []
    for index, source in enumerate(sources):
        provider = PROVIDERS + index * PROVIDER_BYTES
        old = machine.providers[provider]
        axis = machine.point_values(old['axis'])
        sides = {key: machine.point_values(address) for key, address in old['sides'].items()}
        # Clear the former input-only provider before constructing native cached
        # arrays; native layout overlaps the earlier synthetic callback layout.
        machine.u.mem_write(provider, bytes(PROVIDER_STORAGE_BYTES))
        machine.words(provider, ROAD_VTABLE)
        machine.words(provider + 8, CONFIG, GRAPH)
        machine.words(provider + 0x14, OBJECT, FAR_END)
        machine.point_array(provider + ROAD_AXIS, axis)
        for direction in (0, 1):
            for border in (0, 1):
                offset = (ROAD_LEFT if direction else ROAD_RIGHT) + border * ARRAY_BYTES
                machine.point_array(provider + offset, sides[direction, border])
        # A separate minimal metadata record is needed by the real busy accessor
        # (byte +0x75). It must not alias Crossing's output contours.
        metadata = GRAPH_RECORDS + source['id'] * GRAPH_RECORD_BYTES
        machine.point_array(metadata + 4, [])
        machine.words(metadata + 0x20, 0, 0, 0, 0)
        machine.words(metadata + 0x30, source['class'])
        machine.metadata[source['id']] = metadata
        machine.words(provider + ROAD_METADATA, metadata, source['id'])
        machine.floats(provider + ROAD_FLOATS_C4_C8, 0, 0)
        native_roads.append(provider)
    return native_roads


def build(elf, profile, roads):
    machine = IntersectionMachine(elf)
    sources = initialize(machine, profile, roads)
    return finish(machine, sources)


def build_paths(elf, profile, roads):
    machine = IntersectionMachine(elf)
    sources = initialize_paths(machine, profile, roads)
    return finish(machine, sources)


def finish(machine, sources):
    if machine.invoke(PREPARE, (OBJECT,)) != 0 or machine.u.mem_read(OBJECT + 0x94, 1) != b'\1':
        raise ValueError('Native Crossing preparation failed')
    style_record = machine.u.mem_read(OBJECT + CROSSING_STYLE_RECORD, 1)[0]
    if style_record == NO_STYLE_RECORD:
        style_record = 0
    if style_record >= len(sources):
        raise ValueError('Invalid native central style record')
    central_class = machine.read_words(RECORDS + style_record * RECORD_BYTES + 0x30, 1)[0]
    prepared = []
    for index in range(len(sources)):
        record = RECORDS + index * RECORD_BYTES
        prepared.append({'id': machine.read_words(record + RECORD_ID, 1)[0],
                         'fill': machine.point_values(record + 0x78),
                         'outline': machine.point_values(record + 0x58)})
    machine.point_array(OUTPUT, [])
    machine.invoke(GET_MESH, (OBJECT, OUTPUT))
    for provider in install_native_road_objects(machine, sources):
        machine.current_road = machine.read_words(provider + ROAD_ID, 1)[0]
        machine.invoke(ROAD_GET_MESH, (provider, OUTPUT))
    pointer, count = machine.read_words(OUTPUT + 8, 2)
    if not 0 < count <= 1 + len(sources) * 3:
        raise ValueError('Unexpected merged mesh count')
    meshes = [read_mesh(machine, machine.read_words(pointer + index * 4, 1)[0]) for index in range(count)]
    return {'roads': sources, 'prepared': prepared, 'meshes': meshes, 'central_class': central_class,
            'steps': machine.steps, 'cut_trace': machine.cut_trace, 'trim_trace': machine.trim_trace,
            'native_calls': {**dict(machine.native_calls), **dict(machine.crossing_calls)},
            'mock_calls': {hex(address): count for address, count in Counter(machine.mock_calls).items()}}


def mesh_checks(meshes):
    area, degenerate = 0.0, 0
    edges, colors = Counter(), Counter()
    def key(point):
        return tuple(round(v, WELD_DECIMALS) for v in point)
    for mesh in meshes:
        if mesh['normals'] != [[0, 0, 1]] * len(mesh['vertices']):
            raise ValueError('Unexpected intersection normals')
        mesh_area = 0.0
        for at in range(0, len(mesh['indices']), 3):
            points = [mesh['vertices'][i] for i in mesh['indices'][at:at + 3]]
            a, b, c = points
            signed = ((b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0])) / 2
            if abs(signed) < AREA_EPSILON:
                degenerate += 1
                continue
            if signed < 0:
                raise ValueError('Reversed intersection triangle')
            mesh_area += signed
            for p, q in zip(points, points[1:] + points[:1]):
                edges[tuple(sorted((key(p), key(q))))] += 1
        mesh['area'] = mesh_area
        area += mesh_area
        colors[tuple(mesh['color_bgr'])] += mesh_area
    if any(count > 2 for count in edges.values()):
        raise ValueError('Nonmanifold welded native edges')
    boundary = [edge for edge, count in edges.items() if count == 1]
    adjacency = {}
    for a, b in boundary:
        adjacency.setdefault(a, set()).add(b)
        adjacency.setdefault(b, set()).add(a)
    if any(len(neighbors) != 2 for neighbors in adjacency.values()):
        raise ValueError('Native boundary has a gap or T junction')
    remaining, loops = set(adjacency), 0
    while remaining:
        pending = [next(iter(remaining))]
        loops += 1
        while pending:
            point = pending.pop()
            if point in remaining:
                remaining.remove(point)
                pending.extend(adjacency[point])
    return {'area': area, 'degenerate_triangles': degenerate, 'boundary_loops': loops,
            'boundary_edges': len(boundary),
            'area_by_bgr': {','.join(map(str, color)): value for color, value in colors.items()}}


def check_reference(results):
    expected = {
        't': (2, 40, 22, 3, 4955.5), 't_permuted': (2, 40, 22, 3, 4955.5),
        't_rotated': (2, 40, 22, 3, 4955.5), 't_long': (2, 40, 22, 3, 10055.5),
        'cross': (2, 52, 28, 2, 6511), 't_mixed_widths': (5, 40, 22, 2, 4158.525071251393),
        'y': (2, 39, 20, 1, 4974.85889827736),
    }
    for name, result in results.items():
        meshes = result['meshes']
        sizes = (len(meshes), sum(len(m['vertices']) for m in meshes),
                 sum(len(m['indices']) // 3 for m in meshes), result['checks']['degenerate_triangles'])
        if sizes != expected[name][:4] or not math.isclose(result['checks']['area'], expected[name][4], abs_tol=1e-3):
            raise ValueError('Changed native intersection reference: ' + name)
        if result['checks']['boundary_loops'] != 1:
            raise ValueError('Native intersection has multiple boundary loops')
        count = len(result['roads'])
        for function, calls in ((ROAD_GET_MESH, count), (GET_CUT_PARAMETER, 8 * count),
                                (TRIM_PATH, 4 * count), (STRIP, 3 * count)):
            if result['native_calls'].get(hex(function)) != calls:
                raise ValueError('Missing native approach stage')
        if any(c['fraction'] != 0 for c in result['cut_trace'] if c['terminal']):
            raise ValueError('Empty terminal Crossing introduced a cut')
    # Independent unions of axis-aligned rectangles; no native triangulation
    # result is used to calculate these areas.
    for name, length in (('t', 100), ('t_long', 200), ('cross', 100)):
        branches = 4 if name == 'cross' else 3
        asphalt = branches * 11 * length - (121 if branches == 4 else 60.5)
        total = branches * 17 * length - (289 if branches == 4 else 144.5)
        by_color = results[name]['checks']['area_by_bgr']
        if not math.isclose(by_color['80,80,80'], asphalt, abs_tol=1e-5):
            raise ValueError('Native asphalt differs from rectangular union')
        if not math.isclose(by_color['120,120,120'], total - asphalt, abs_tol=1e-5):
            raise ValueError('Native border differs from rectangular union')
    def cloud(result, rotate=False):
        return sorted((tuple(m['color_bgr']), tuple(round(v, 4) for v in ((-p[1], p[0], p[2]) if rotate else p)))
                      for m in result['meshes'] for p in m['vertices'])
    if cloud(results['t']) != cloud(results['t_permuted']):
        raise ValueError('Native approach permutation mismatch')
    if cloud(results['t'], True) != cloud(results['t_rotated']):
        raise ValueError('Native approach rotation mismatch')


def export_overview(path, results):
    names = ('t', 'cross', 'y', 't_rotated', 't_mixed_widths', 't_permuted')
    lines = ['<svg xmlns="http://www.w3.org/2000/svg" width="960" height="640" viewBox="0 0 960 640">',
             '<rect width="960" height="640" fill="#20242a"/>',
             '<g fill="#eeeeee" font-family="sans-serif"><text x="20" y="25" font-size="17">Native KDK: central insert + trimmed approaches + border bands</text>',
             '<text x="20" y="47" font-size="12">Original vertices, triangles and KDX colors. Top view; stock camera and materials are not applied.</text></g>']
    for index, name in enumerate(names):
        cx, cy = 160 + (index % 3) * 320, 185 + (index // 3) * 285
        for mesh in results[name]['meshes']:
            color = '#%02x%02x%02x' % tuple(reversed(mesh['color_bgr']))
            for at in range(0, len(mesh['indices']), 3):
                points = ' '.join('%g,%g' % (cx + mesh['vertices'][i][0] * 1.1, cy - mesh['vertices'][i][1] * 1.1)
                                  for i in mesh['indices'][at:at + 3])
                lines.append('<polygon points="%s" fill="%s" stroke="%s" stroke-width="0.15"/>' % (points, color, color))
        lines.append('<text x="%g" y="%g" fill="#eeeeee" font-family="sans-serif" font-size="13">%s</text>' % (cx - 140, cy + 135, name))
    lines.append('</svg>')
    path.write_text('\n'.join(lines) + '\n')


def check_trim_polyline(elf):
    machine = IntersectionMachine(elf)
    path = MEMORY + 0xB000
    points = [(0, 0, 0), (0, 10, 0), (0, 20, 0), (20, 20, 0), (40, 20, 0)]
    machine.point_array(path, points)
    machine.invoke(TRIM_PATH, (path, float_word(0.25), float_word(0.5)))
    result = machine.point_values(path)
    if result != [[0, 15, 0], [0, 20, 0], [10, 20, 0]]:
        raise ValueError('Native multisegment trim reference changed')
    return {'input': points, 'fractions': [0.25, 0.5], 'output': result,
            'scope': 'Both cut distances use original length 60: 15 from start, 30 from end.'}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('pathfinder', type=Path)
    parser.add_argument('kdx', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    elf = SavedELF(args.pathfinder, PATHFINDER_SHA256)
    for address, word in PINNED_WORDS.items():
        if elf.word(address) != word:
            raise ValueError('Changed intersection instruction at %#x' % address)
    profile = geometry_profile(args.kdx.read_bytes(), args.kdx.name)
    results = {}
    for name, roads in fixtures():
        result = build(elf, profile, roads)
        result['checks'] = mesh_checks(result['meshes'])
        results[name] = result
        print(name, len(result['meshes']), 'meshes', result['checks'])
    check_reference(results)
    multisegment = check_trim_polyline(elf)
    print('Native full-intersection reference and boundary checks passed')
    args.output.mkdir(parents=True, exist_ok=False)
    export_overview(args.output / 'overview.svg', results)
    for name, result in results.items():
        for index, mesh in enumerate(result['meshes']):
            export_obj(args.output / f'{name}-{index}.obj', mesh)
    (args.output / 'intersection.json').write_text(json.dumps({
        'sha256': elf.sha256, 'profile': profile, 'fixtures': results, 'multisegment_trim': multisegment,
        'scope': 'Native Crossing and native trimmed approaches with cached native-offset sides. Synthetic straight roads and empty far-end Crossing; no PSF, camera, GPU or runtime integration.'
    }, indent=2) + '\n')


if __name__ == '__main__':
    main()
