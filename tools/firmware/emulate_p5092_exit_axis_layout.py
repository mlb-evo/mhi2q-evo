#!/usr/bin/env python3
"""Execute OEM ExitView source-axis producers and stock configuration dispatch.

The EVX configuration vptr is materialized by the actual derived-constructor
store slice. Its native virtual getter executes without a synthetic boolean.
Collections, axis producers, curve constructors, splits and endpoint frames run
unchanged. Model descriptors are explicit synthetic inputs; their native situation,
direction and lane-range queries execute without mocks. This is not identifier
parsing, CarPlay admission, hatching or GPU validation.
"""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import sys
import xml.etree.ElementTree as ET

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.emulate_p5092_kdk_input import PATHFINDER_SHA256, INPUT, OUTPUT, OBJECT, STACK
from tools.firmware.emulate_p5092_exit_axis import (
    machine, IDENTITY, PIC_BASE, END_FRAME, MATRIX, CLIP_AXIS, LANE_RECORD, segment_points,
)
from tools.firmware.emulate_p5092_exit_center import bindings, word, number, XML_SHA256
from tools.firmware.emulate_p5092_exit_curves import c_values

AXES, LANE_VECTOR, LANE_RECORDS = INPUT + 0x8000, INPUT + 0xb000, INPUT + 0xb100
FIRST_AXIS, SECOND_AXIS = 0x13719B8, 0x136EEB8
COLLECTION_INIT, COLLECTION_COUNT, COLLECTION_AT = 0x137B51C, 0x137B820, 0x137B128
CONFIG_STORE_BEGIN, CONFIG_STORE_END = 0xEB9A64, 0xEB9A84
CONFIG_VTABLE, CONFIG_GETTER_SLOT, CONFIG_GETTER = 0x1728528, 0x1C, 0xEB05EC
ANGLES_EXIT_OFFSET, ANGLES_BIFURCATION_OFFSET = 0x5BC, 0x5FC


def configure(elf, offsets, values):
    return apply_config(machine(elf), offsets, values)


def apply_config(m, offsets, values):
    """Stock EVX configuration on an existing machine (e.g. after decoding)."""
    from unicorn.arm_const import UC_ARM_REG_R4, UC_ARM_REG_R5
    m.u.reg_write(UC_ARM_REG_R4, INPUT)
    m.u.reg_write(UC_ARM_REG_R5, PIC_BASE)
    m.u.emu_start(CONFIG_STORE_BEGIN, CONFIG_STORE_END, count=20)
    assert m.u.reg_read(m.pc) == CONFIG_STORE_END
    assert m.read_words(INPUT, 1)[0] == CONFIG_VTABLE
    getter = m.read_words(CONFIG_VTABLE + CONFIG_GETTER_SLOT, 1)[0]
    assert getter == CONFIG_GETTER
    m.execute(getter, INPUT)
    assert m.u.reg_read(m.regs[0]) == 1
    # Common scale initializer EB1990/EB19B4; no alternate profile is selected.
    m.floats(INPUT + 4, 1)
    for name, element in values.items():
        if name in offsets and element.tag in ('size', 'float', 'bool', 'visibility'):
            m.floats(INPUT + offsets[name], float(element.attrib['value']))
    for name, address, count in (('AnglesExit', ANGLES_EXIT_OFFSET, 16),
                                 ('AnglesBifurcation', ANGLES_BIFURCATION_OFFSET, 2)):
        angles = list(map(float, values[name].attrib['value'].split()))
        assert len(angles) == count
        m.floats(INPUT + address, *angles)
    m.words(OBJECT + 4, INPUT)

    return m


def model(m, kind, direction, mode):
    """Materialize native descriptor fields; execute their real query methods."""
    base, first, second = OBJECT + 8, OBJECT + 0x20, INPUT + 0x9000
    m.words(first, second if kind in (2, 3) else 0)
    for index, descriptor in enumerate((first, second)):
        directions = INPUT + 0xa000 + index * 0x200
        lane_descriptors = directions + 0x80
        records = LANE_RECORDS + index * 0x200
        current = direction if (kind != 3 or index == 1) else 8
        choices = [7, 9] if mode and index == 0 else [current]
        lane_directions = [7, 9, 9] if len(choices) == 2 else [current] * 3
        m.words(directions, *choices)
        m.words(descriptor + 8, directions, directions + len(choices) * 4,
                directions + len(choices) * 4)
        m.words(descriptor + 0x18, current)
        m.words(descriptor + 0x1c, lane_descriptors, lane_descriptors + 3 * 20,
                lane_descriptors + 3 * 20)
        for i, lane_direction in enumerate(lane_directions):
            m.words(lane_descriptors + i * 20 + 4, lane_direction)
            m.words(records + i * 32, lane_descriptors + i * 20)
            m.floats(records + i * 32 + 0xc, 2 - i, 2 - i)
        m.words(base + (0x50 if index == 0 else 0x68), records, records + 3 * 32,
                records + 3 * 32)


def rows(m, collection):
    m.execute(COLLECTION_COUNT, collection)
    count = m.u.reg_read(m.regs[0])
    assert 0 < count <= 3
    result = []
    for i in range(count):
        m.execute(COLLECTION_AT, collection, i)
        address = m.u.reg_read(m.regs[0])
        p = segment_points(m, address)
        result.append(dict(points=[p[k] for k in ('start', 'control1', 'control2', 'end')],
                           nominal_length=number(m.read_words(address + 0x38, 1)[0]),
                           depth=m.read_words(address + 0x1c, 1)[0],
                           source_mark=m.u.mem_read(address + 0x3c, 1)[0],
                           stage=list(m.read_words(address + 0x40, 2))))
    return result


def generate(elf, offsets, values, kind, direction, mode, parent):
    m = configure(elf, offsets, values)
    model(m, kind, direction, mode)
    m.execute(COLLECTION_INIT, AXES)
    m.words(STACK, *[word(v) for v in parent[1:]])
    m.execute(SECOND_AXIS if kind == 3 else FIRST_AXIS, OBJECT, AXES, direction, word(parent[0]))
    result = rows(m, AXES)
    assert len(result) == (1 if kind == 1 else 3 if kind == 2 else 2)
    # Use the real collection endpoint accessor and endpoint-frame method.
    m.execute(0x137A74C, AXES)
    m.execute(END_FRAME, m.u.reg_read(m.regs[0]), MATRIX, word(1))
    frame = list(struct.unpack('<16f', m.u.mem_read(MATRIX, 64)))
    return dict(kind=kind, direction=direction, model_mode=mode, parent=list(parent),
                segments=result, end_frame=frame)


def straight_arrow(elf, offsets, values):
    m = configure(elf, offsets, values)
    model(m, 0, 8, 0)
    prefix = OBJECT + 0x14c
    m.execute(COLLECTION_INIT, prefix)
    m.words(STACK, *[word(v) for v in IDENTITY[3:]])
    m.execute(0x136D914, OBJECT, *[word(v) for v in IDENTITY[:3]])
    prefix_rows = rows(m, prefix)
    m.execute(0x137A74C, prefix)
    m.execute(END_FRAME, m.u.reg_read(m.regs[0]), MATRIX, word(1))
    frame = list(struct.unpack('<16f', m.u.mem_read(MATRIX, 64)))
    m.execute(COLLECTION_INIT, AXES)
    m.words(STACK, *[word(v) for v in frame[1:]])
    m.execute(FIRST_AXIS, OBJECT, AXES, 8, word(frame[0]))
    source_rows = rows(m, AXES)
    m.words(OUTPUT, 0, 0, 0)
    m.words(STACK, 0, word(0))
    m.execute(CLIP_AXIS, OBJECT, prefix, LANE_RECORD, OUTPUT)
    m.words(STACK, 1, word(float(values['ArrowLength'].attrib['value'])))
    m.execute(CLIP_AXIS, OBJECT, AXES, LANE_RECORD, OUTPUT)
    start, end, _ = m.read_words(OUTPUT, 3)
    clipped = [segment_points(m, p) for p in range(start, end, 56)]
    assert len(clipped) == 5
    assert clipped[-2]['end'][1] == 138.1883544921875
    assert clipped[-1]['end'][1] == 163.59536743164062
    return dict(prefix=prefix_rows, source=source_rows, clipped=clipped)


def inspect(elf, xml):
    assert hashlib.sha256(xml.read_bytes()).hexdigest() == XML_SHA256
    assert elf.word(CONFIG_GETTER) == 0xE3A00001
    assert elf.word(0xEB9A80) == 0xE5843000
    offsets = bindings(elf)
    values = {e.attrib['name']: e for e in ET.parse(xml).getroot() if 'name' in e.attrib}
    result = []
    for kind in (0, 2, 3):
        for direction in range(1, 16):
            result.append(generate(elf, offsets, values, kind, direction, 0, IDENTITY))
    for direction in (7, 9):
        result.append(generate(elf, offsets, values, 1, direction, 1, IDENTITY))
        result.append(generate(elf, offsets, values, 2, direction, 1, IDENTITY))
    rotated = (0, 1, 0, 35, -1, 0, 0, -20, 0, 0, 1, 0, 0, 0, 0, 1)
    for kind, direction, mode in ((0, 9, 0), (1, 7, 1), (2, 7, 0), (2, 9, 1), (3, 9, 0)):
        result.append(generate(elf, offsets, values, kind, direction, mode, rotated))
    # A complete linked turn pair: native outgoing frame of first leg anchors
    # the native second-leg producer. This records geometry, not lane matching.
    first = generate(elf, offsets, values, 2, 9, 0, IDENTITY)
    result.append(generate(elf, offsets, values, 3, 7, 0, first['end_frame']))
    return result, straight_arrow(elf, offsets, values), lane_spans(elf, offsets, values)


def lane_spans(elf, offsets, values):
    m = configure(elf, offsets, values)
    model(m, 0, 8, 0)
    descriptor, records = OBJECT + 0x20, INPUT + 0xa080
    first, last = OUTPUT + 0x800, OUTPUT + 0x804
    result = []
    for directions in ([], [7], [7, 7, 9], [7, 8, 9], [7, 9, 7],
                       [9, 9, 8, 8, 7, 7], [8] * 8):
        m.words(descriptor + 0x1c, records, records + len(directions) * 20,
                records + len(directions) * 20)
        for i, direction in enumerate(directions):
            m.words(records + 20 * i + 4, direction)
        for direction in (7, 8, 9, 15):
            m.words(STACK, direction)
            m.execute(0x1369194, OBJECT + 8, 0, first, last)
            low, high = (struct.unpack('<i', m.u.mem_read(p, 4))[0] for p in (first, last))
            result.append(dict(directions=directions, direction=direction, first=low, last=high,
                               members=sum(1 << i for i, d in enumerate(directions) if d == direction)))
    return result


def fixture(cases, arrow, spans):
    lines = ['/* Native ExitView source-axis producers; generated by',
             ' * emulate_p5092_exit_axis_layout.py; Pathfinder SHA256',
             ' * ' + PATHFINDER_SHA256 + '. */',
             'static const struct {',
             '    unsigned kind, direction, model_mode, count;',
             '    float parent[16], points[3][4][3], lengths[3];',
             '    unsigned depths[3], marks[3], stages[3][2];',
             '    float end_frame[16];',
             '} native_axis_layouts[] = {']
    for row in cases:
        segments = row['segments']
        lines.append('    { %d, %d, %d, %d,' % (row['kind'], row['direction'], row['model_mode'], len(segments)))
        lines.append('      ' + c_values(row['parent']) + ',')
        lines.append('      {' + ', '.join('{' + ', '.join(c_values(p) for p in s['points']) + '}' for s in segments) + '},')
        lines.append('      ' + c_values([s['nominal_length'] for s in segments]) + ',')
        for key in ('depth', 'source_mark'):
            lines.append('      {' + ', '.join(str(s[key]) for s in segments) + '},')
        lines.append('      {' + ', '.join('{' + ', '.join(map(str, s['stage'])) + '}' for s in segments) + '},')
        lines.append('      ' + c_values(row['end_frame']) + ' },')
    lines.extend(['};', 'static const float native_straight_shaft_tip[2] = ' +
                  c_values([arrow['clipped'][-2]['end'][1], arrow['clipped'][-1]['end'][1]]) + ';'])
    lines.extend(['static const struct {',
                  '    unsigned count, directions[8], direction;',
                  '    int first, last;',
                  '    unsigned members;',
                  '} native_lane_spans[] = {'])
    for row in spans:
        directions = ', '.join(map(str, row['directions'])) or '0'
        lines.append('    { %d, {%s}, %d, %d, %d, %d },' % (
            len(row['directions']), directions, row['direction'], row['first'], row['last'], row['members']))
    lines.append('};')
    return '\n'.join(lines + [''])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('library', type=Path)
    parser.add_argument('xml', type=Path)
    parser.add_argument('report', type=Path)
    parser.add_argument('fixture', type=Path)
    args = parser.parse_args()
    cases, arrow, spans = inspect(SavedELF(args.library, PATHFINDER_SHA256), args.xml)
    args.report.write_text(json.dumps(dict(library_sha256=PATHFINDER_SHA256,
                                         native_cases=cases, straight_arrow=arrow, lane_spans=spans), indent=2) + '\n')
    args.fixture.write_text(fixture(cases, arrow, spans))
    print('OEM axis producers:', len(cases), 'layouts; stock-config straight shaft/tip verified')


if __name__ == '__main__':
    main()
