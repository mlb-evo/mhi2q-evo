#!/usr/bin/env python3
"""Probe saved ExitView straight-axis generation and clipping with local ARM.

The manually supplied 1/950 lane below is the virtual-false branch, retained as
primitive-input evidence. Actual stock EVX dispatch selects the true branch;
emulate_p5092_exit_axis_layout.py verifies that producer and current placement.

The main-road scalar policy, cubic segment constructor, endpoint frame, lane
translation, curve split, head extension/trimming and geometry math execute as
saved. The model-mode query and collections use explicit synthetic receivers;
this does not execute identifier parsing, a complete scene or a GPU. The captured
arrow constructor input is also executed through the shared native3D builder. It is an
isolated ordinary-road branch proof, not a claim that every CarPlay lane record
selects this branch. Standard libm sine/cosine and atan2 are host receivers.
"""
import argparse
import hashlib
import json
import math
from pathlib import Path
import struct
import sys
import xml.etree.ElementTree as ET

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.emulate_p5092_kdk_input import (
    PATHFINDER_SHA256, INPUT, OUTPUT, OBJECT, STACK,
)
from tools.firmware.emulate_p5092_kdk_geometry import GeometryMachine, build as build_arrow
from tools.firmware.emulate_p5092_exit_center import bindings, word, number, XML_SHA256

MAIN_AXIS = 0x136D914
SEGMENT_INIT = 0x137AE5C
END_FRAME = 0xEAECA4
CLIP_AXIS = 0x13730A0
PIC_BASE = 0x173CD30
SEGMENT_VTABLE_GOT_OFFSET = 0xD78
SOURCE_STRIDE, RESULT_STRIDE = 72, 56
MATRIX = INPUT + 0x4000
SOURCES = INPUT + 0x2000
LANE_RECORD = INPUT + 0x3000
IDENTITY = tuple(1 if i % 5 == 0 else 0 for i in range(16))


def machine(elf):
    m = GeometryMachine(elf)

    def sine_cosine():
        x, quadrant = m.args()[:2]
        if quadrant not in (0, 1):
            raise ValueError('Unexpected libm sine/cosine quadrant')
        m.ret(word(math.sin(number(x) + quadrant * math.pi / 2)))

    def atan2_double():
        args = m.args()
        y = struct.unpack('<d', struct.pack('<II', *args[:2]))[0]
        x = struct.unpack('<d', struct.pack('<II', *args[2:]))[0]
        low, high = struct.unpack('<II', struct.pack('<d', math.atan2(y, x)))
        m.u.reg_write(m.regs[1], high)
        m.ret(low)

    m.mocks[0x6F800] = sine_cosine
    m.mocks[0x6F0A4] = atan2_double
    m.mocks[0x7070C] = lambda: m.ret(word(math.atan2(
        number(m.args()[0]), number(m.args()[1]))))
    return m


def source_segment(m, target, start, length, transform, angle=0, pivot_x=0):
    m.floats(MATRIX, *transform)
    m.words(STACK, word(pivot_x), MATRIX)
    m.execute(SEGMENT_INIT, target, word(start), word(length), word(angle))
    vtable = m.read_words(PIC_BASE + SEGMENT_VTABLE_GOT_OFFSET, 1)[0] + 8
    m.words(target, vtable)
    m.floats(target + 0x38, length)


def segment_points(m, address):
    values = struct.unpack('<14f', m.u.mem_read(address, RESULT_STRIDE))
    return dict(start=list(values[1:4]), end=list(values[4:7]),
                control1=list(values[8:11]), control2=list(values[11:14]))


def main_axis(elf, config):
    m = machine(elf)
    m.words(OBJECT + 4, INPUT)
    for name in ('EntranceLength', 'Shoulder1Length', 'Ramp1Length'):
        m.floats(INPUT + config[name][0], config[name][1])
    captured = []

    def capture():
        collection, index, start, length = m.args()
        captured.append(dict(collection_offset=hex(collection - OBJECT),
                             index=index, start=number(start), length=number(length)))
        m.ret()

    m.mocks.update({
        0x136935C: lambda: m.ret(0),  # explicit ordinary-road branch
        0x137D3B0: lambda: m.ret(),  # resize source segment collection
        0x137B1B8: capture,  # capture scalar segment-construction arguments
        0x1368FEC: lambda: m.ret(LANE_RECORD),  # empty synthetic lane records
        0x137A76C: lambda: m.ret(),  # lane-index metadata only
    })
    m.execute(MAIN_AXIS, OBJECT, word(1), word(0), word(0))
    assert all(row['collection_offset'] == '0x14c' for row in captured)
    return captured


def split_scalar(points, t):
    """Standard de Casteljau reference; production uses single-precision floats."""
    a, b, c, d = points
    ab, bc, cd = a + t * (b - a), b + t * (c - b), c + t * (d - c)
    abc, bcd = ab + t * (bc - ab), bc + t * (cd - bc)
    mid = abc + t * (bcd - abc)
    return (a, ab, abc, mid), (mid, bcd, cd, d)


def inspect(elf, xml):
    if hashlib.sha256(xml.read_bytes()).hexdigest() != XML_SHA256:
        raise ValueError('Changed original ExitView XML')
    for address, expected in ((MAIN_AXIS, 0xE24DD010),
                              (SEGMENT_INIT, 0xEEF65A00),
                              (END_FRAME, 0xEE072A90), (CLIP_AXIS, 0xE92D4FF0)):
        assert elf.word(address) == expected, hex(address)
    offset_table = bindings(elf)
    values = {e.attrib['name']: e.attrib for e in ET.parse(xml).getroot()
              if 'name' in e.attrib}
    config = {name: (offset_table[name], float(values[name]['value'])) for name in (
        'EntranceLength', 'Shoulder1Length', 'Ramp1Length', 'Bend1Length',
        'Shoulder2Length', 'Ramp2Length', 'ExitLength', 'ArrowLength',
        'ArrowHeadLength', 'LaneWidth', 'BorderMarkingWidth')}
    captured = main_axis(elf, config)
    m = machine(elf)
    final = captured[-1]
    source_segment(m, OUTPUT, final['start'], final['length'], IDENTITY)
    m.execute(END_FRAME, OUTPUT, MATRIX, word(1))
    frame = struct.unpack('<16f', m.u.mem_read(MATRIX, 64))
    assert frame[7] == final['start'] + final['length']
    bend = config['Bend1Length'][1]
    exit_length = sum(config[name][1] for name in (
        'Shoulder2Length', 'Ramp2Length', 'ExitLength'))
    m.words(OBJECT + 4, INPUT)
    m.floats(INPUT + 4, 1)
    for name in ('ArrowHeadLength', 'LaneWidth', 'BorderMarkingWidth'):
        m.floats(INPUT + config[name][0], config[name][1])
    source_count = len(captured)
    m.mocks[0x137B820] = lambda: m.ret(source_count)
    m.mocks[0x137B098] = lambda: m.ret(SOURCES + m.args()[1] * SOURCE_STRIDE)
    m.words(OUTPUT, 0, 0, 0)
    for i, row in enumerate(captured):
        source_segment(m, SOURCES + i * SOURCE_STRIDE,
                       row['start'], row['length'], IDENTITY)
    m.words(STACK, 0, word(0))
    m.execute(CLIP_AXIS, OBJECT, SOURCES, LANE_RECORD, OUTPUT)
    # Legacy virtual-false branch at 1371A78, not the stock EVX dispatch.
    source_segment(m, SOURCES, 0, bend, frame)
    source_segment(m, SOURCES + SOURCE_STRIDE, bend, exit_length, frame)
    source_rows = [segment_points(m, SOURCES + i * SOURCE_STRIDE) for i in range(2)]
    source_count = 2
    m.words(STACK, 1, word(config['ArrowLength'][1]))
    m.execute(CLIP_AXIS, OBJECT, SOURCES, LANE_RECORD, OUTPUT)
    start, end, capacity = m.read_words(OUTPUT, 3)
    assert start <= end <= capacity and (end - start) % RESULT_STRIDE == 0
    rows = [segment_points(m, address) for address in range(start, end, RESULT_STRIDE)]
    assert len(rows) == 6
    assert rows[-1]['end'][1] == 167.6256866455078
    arrow = {}

    def capture_arrow():
        _, params = m.args()[:2]
        pointer, count = m.read_words(params + 8, 2)
        arrow.update(axis=[list(point) for point in struct.iter_unpack(
            '<fff', m.u.mem_read(pointer, count * 12))],
            tip=list(struct.unpack('<fff', m.u.mem_read(params + 0x20, 12))),
            head_width=number(m.read_words(params + 0x2c, 1)[0]),
            head_length=number(m.read_words(params + 0x30, 1)[0]),
            shaft_width=number(m.read_words(params + 0x34, 1)[0]),
            height=number(m.read_words(params + 0x38, 1)[0]),
            bevel=number(m.read_words(params + 0x3c, 1)[0]))
        m.ret()

    for name in ('ArrowLineWidth', 'ArrowHeadWidth', 'ArrowHeight', 'ArrowBevelRadius'):
        m.floats(INPUT + offset_table[name], float(values[name]['value']))
    m.mocks[0xEAC044] = capture_arrow
    m.mocks[0xAA940C] = lambda: m.ret()
    m.execute(0x136EC90, OBJECT, OUTPUT, 1)
    assert arrow['tip'][:2] == rows[-1]['end'][:2]
    parameters = {name: arrow[field] for name, field in (
        ('ArrowHeadWidth', 'head_width'), ('ArrowHeadLength', 'head_length'),
        ('ArrowLineWidth', 'shaft_width'), ('ArrowHeight', 'height'),
        ('ArrowBevelRadius', 'bevel'))}
    mesh = build_arrow(elf, arrow['axis'], arrow['tip'], parameters)
    layers = sorted(set(vertex[2] for vertex in mesh['vertices']))
    assert layers == [0, 3, 3.299999952316284]
    mesh_summary = dict(z_layers=layers, vertex_count=len(mesh['vertices']),
                        y_min=min(vertex[1] for vertex in mesh['vertices']),
                        y_max=max(vertex[1] for vertex in mesh['vertices']),
                        contour_z={key: sorted(set(point[2] for point in points))
                                   for key, points in mesh['contours'].items()})
    shadow_mesh = INPUT + 0xa000
    shadow_normal = INPUT + 0xb000
    m.floats(INPUT + offset_table['ArrowOutlineWidth'], float(values['ArrowOutlineWidth']['value']))
    light = values['LightDirection']
    shadow_ratio = (.1 - arrow['height']) / float(light['z'])
    shadow_offset = [float(light['x']) * shadow_ratio,
                     float(light['y']) * shadow_ratio, 0]
    m.floats(shadow_normal, *shadow_offset)
    m.words(STACK, 1, shadow_normal)
    m.execute(0x136F724, OBJECT, shadow_mesh, OUTPUT, 1)
    shadow_pointer, shadow_count = m.read_words(shadow_mesh + 0x48, 2)
    shadow_vertices = list(struct.iter_unpack('<fff', m.u.mem_read(shadow_pointer, shadow_count * 4)))
    shadow_summary = dict(
        function='0x136f724', terminal_segment=True, inner_silhouette=True,
        offset=shadow_offset, color=values['ShadowColor']['value'],
        vertices=[list(point) for point in shadow_vertices],
        scope='Native flat-arrow silhouette with offset recipe from13737AC; actual mode selector not executed')
    assert all(point[2] == 0 for point in shadow_vertices)
    assert len(shadow_vertices) == 23
    source = source_rows[-1]
    source_y = [source[key][1] for key in ('start', 'control1', 'control2', 'end')]
    t = (config['ArrowLength'][1] - bend) / exit_length
    left, right = split_scalar(source_y, t)
    # Native EAF698 sums the sampled segment chord lengths. On this monotonic
    # straight segment the result is endpoint distance (up to float rounding).
    remaining_length = right[-1] - right[0]
    head_t = config['ArrowHeadLength'][1] / remaining_length
    head, _ = split_scalar(right, head_t)
    assert abs(left[-1] - rows[-2]['end'][1]) < 0.0001
    assert abs(head[-1] - rows[-1]['end'][1]) < 0.0001
    return dict(library_sha256=elf.sha256, scope=__doc__,
                executed=dict(main_axis=hex(MAIN_AXIS), segment_init=hex(SEGMENT_INIT),
                              end_frame=hex(END_FRAME), clipping=hex(CLIP_AXIS)),
                main_axis_policy=captured, outgoing_frame=list(frame),
                straight_recipe=dict(
                    source_control_factors=[number(elf.word(0x137B090)),
                                            number(elf.word(0x137B08C))],
                    main_prefix='EntranceLength + Shoulder1Length + Ramp1Length',
                    outgoing_segment1='Bend1Length',
                    outgoing_segment2='Shoulder2Length + Ramp2Length + ExitLength',
                    outgoing_segment2_length=exit_length,
                    shaft_split_t=t, reference_shaft_split=list(left),
                    head_remainder=list(right), reference_remainder_length=remaining_length,
                    head_split_t=head_t, reference_head=list(head),
                    constructor_head_length='distance(native tip, final shaft point)',
                    split_method='de Casteljau; t from nominal configured segment length, not arc length'),
                synthetic_ordinary_lane_source=source_rows, clipped_lane_axis=rows, native_arrow_constructor_input=arrow, native_mesh=mesh_summary, native_shadow_fixture=shadow_summary,
                limitations=[
                    'Ordinary two-segment lane branch selected from static instructions; identifier parser not executed',
                    'Source collection traversal and model mode use explicit receivers',
                    'Native arrow binder and shared3D mesh constructor executed; camera/GPU not executed',
                    'Result is native cubic clipping, not linear length addition',
                ])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('library', type=Path)
    parser.add_argument('xml', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    result = inspect(SavedELF(args.library, PATHFINDER_SHA256), args.xml)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(result, indent=2) + '\n')
    print('OEM ExitView ordinary-axis scalar policy, frame and native clipping passed')


if __name__ == '__main__':
    main()
