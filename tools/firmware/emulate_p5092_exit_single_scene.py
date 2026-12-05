#!/usr/bin/env python3
"""Execute complete constant-lane single ExitView geometry producers locally.

Actual model queries, prefix/exit axes, road/relation/strip producers, route caller,
clipping and arrow binder execute. Inputs are explicit native descriptor fixtures;
identifier decoding, live admission, camera scheduling and GPU pixels are not
claimed. Only the ArrowMesh constructor/destructor receivers capture its inputs.
"""
import argparse
import json
from pathlib import Path
import struct
import sys
import xml.etree.ElementTree as ET

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.emulate_p5092_exit_axis_layout import (
    configure, model, bindings, word, number, PATHFINDER_SHA256, INPUT, OUTPUT, OBJECT,
    STACK, IDENTITY, AXES, LANE_RECORDS, COLLECTION_INIT, COLLECTION_AT, COLLECTION_COUNT,
    END_FRAME, MATRIX, FIRST_AXIS, CLIP_AXIS,
)
from tools.firmware.emulate_p5092_exit_curves import c_values
from tools.firmware.emulate_p5092_exit_center import XML_SHA256
import hashlib

ROUTE_CALLER, ARROW_BINDER, ARROW_MESH = 0x13735D8, 0x136EC90, 0xEAC044
ROAD_PRODUCER, STRIP_PASS, BORDER_PASS = 0x1370CEC, 0x13FF674, 0x13FF51C
VECTOR, RELATIONS, MESH = INPUT + 0x6000, INPUT + 0x7000, INPUT + 0x10000


def mesh(m):
    result = {}
    for key, offset, stride in (('positions', 0x48, 3), ('uvs', 0x80, 2)):
        pointer, count = m.read_words(MESH + offset, 2)
        assert count % stride == 0 and count <= 2048
        result[key] = [list(p) for p in struct.iter_unpack('<' + 'f' * stride,
                                                         m.u.mem_read(pointer, count * 4))]
    pointer, count = m.read_words(MESH + 0x28, 2)
    assert count <= 1024
    result['indices'] = list(struct.unpack('<' + 'H' * count, m.u.mem_read(pointer, count * 2)))
    return result


def scene(elf, offsets, values, direction, lanes, entrance=0, outgoing=0,
          lane_directions=None, recommended=None):
    m = configure(elf, offsets, values)
    model(m, 0, direction, 0)
    directions = list(lane_directions) if lane_directions is not None else [direction] * lanes
    assert len(directions) == lanes and 0 < lanes <= 8
    choices = sorted(set(directions))
    assert len(choices) <= 3
    recommendation = (1 << lanes) - 1 if recommended is None else recommended
    typed_config(m, offsets, values)
    descriptor, records = OBJECT + 0x20, INPUT + 0xa080
    direction_vector = INPUT + 0xa000
    m.words(direction_vector, *choices)
    m.words(descriptor + 8, direction_vector, direction_vector + 4 * len(choices),
            direction_vector + 4 * len(choices))
    m.words(descriptor + 0x1c, records, records + lanes * 20, records + lanes * 20)
    m.words(OBJECT + 8 + 0x50, LANE_RECORDS, LANE_RECORDS + lanes * 32,
            LANE_RECORDS + lanes * 32)
    for i in range(lanes):
        physical = lanes - 1 - i
        m.u.mem_write(records + i * 20, bytes(20))
        m.words(records + i * 20 + 4, directions[physical])
        if recommended is not None:
            m.u.mem_write(records + i * 20 + 0xd, bytes([bool(recommendation & (1 << physical))]))
        m.words(LANE_RECORDS + i * 32, records + i * 20)
        m.floats(LANE_RECORDS + i * 32 + 0xc, lanes - 1 - i + entrance,
                 lanes - 1 - i + outgoing)
        if i + 1 < lanes:
            # The dashed incoming boundary ends at stage 3 when rows diverge.
            end_stage = 4 if directions[physical] == directions[physical - 1] else 3
            m.words(RELATIONS + i * 20, word(-1), 0, end_stage, 2, i)
    m.words(OBJECT + 8 + 0x80, RELATIONS, RELATIONS + (lanes - 1) * 20,
            RELATIONS + (lanes - 1) * 20)
    result = produce(m, choices, [LANE_RECORDS + i * 32 for i in range(lanes)])
    for arrow in result['arrows']:
        arrow['position'] = lanes - 1 - arrow.pop('row')
    return dict(direction=direction, lanes=lanes, directions=directions,
                recommended=recommendation, **result)


def typed_config(m, offsets, values):
    """Full scalar/boolean config types, unlike a float-only primitive fixture."""
    for name, element in values.items():
        if name in offsets and element.tag in ('visibility', 'bool'):
            m.u.mem_write(INPUT + offsets[name], bytes([int(element.attrib['value'])]))


def produce(m, choices, rows):
    """Native producers over the model already at OBJECT + 8: prefix and
    per-direction axes, route caller and arrow binder per prepared row, road
    and marking strips per source, and camera positions per stage."""
    from unicorn import UC_HOOK_CODE
    branches = [AXES + i * 0x38 for i in range(len(choices))]
    for collection in (OBJECT + 0xa4, OBJECT + 0x14c, *branches):
        m.execute(COLLECTION_INIT, collection)
    m.words(STACK, *[word(v) for v in IDENTITY[3:]])
    m.execute(0x136D914, OBJECT, *[word(v) for v in IDENTITY[:3]])
    m.execute(0x137A74C, OBJECT + 0x14c)
    m.execute(END_FRAME, m.u.reg_read(m.regs[0]), MATRIX, word(1))
    frame = list(struct.unpack('<16f', m.u.mem_read(MATRIX, 64)))
    for collection, choice in zip(branches, choices):
        m.words(STACK, *[word(v) for v in frame[1:]])
        m.execute(FIRST_AXIS, OBJECT, collection, choice, word(frame[0]))
    m.words(OBJECT + 0x184, AXES, AXES + len(branches) * 0x38,
            AXES + len(branches) * 0x38)
    clip_calls, arrows = [], []

    def trace(u, address, size, data):
        _, collection, _, _ = m.args()
        terminal, length = m.read_words(m.u.reg_read(m.sp), 2)
        clip_calls.append(dict(collection=hex(collection - OBJECT), terminal=terminal,
                               length=number(length)))

    def capture():
        _, params = m.args()[:2]
        pointer, count = m.read_words(params + 8, 2)
        assert count < 128
        arrows.append(dict(body=[list(p) for p in struct.iter_unpack(
            '<fff', m.u.mem_read(pointer, count * 12))],
            tip=list(struct.unpack('<fff', m.u.mem_read(params + 0x20, 12))),
            width=number(m.read_words(params + 0x34, 1)[0]),
            head_width=number(m.read_words(params + 0x2c, 1)[0]),
            height=number(m.read_words(params + 0x38, 1)[0]),
            bevel=number(m.read_words(params + 0x3c, 1)[0])))
        m.ret()

    m.u.hook_add(UC_HOOK_CODE, trace, begin=CLIP_AXIS, end=CLIP_AXIS)
    m.mocks[ARROW_MESH] = capture
    m.mocks[0xAA940C] = lambda: m.ret()  # temporary binder array destructor only
    for i, row in enumerate(rows):
        m.words(OUTPUT, 0, 0, 0)
        m.words(STACK, 1)
        m.execute(ROUTE_CALLER, OBJECT, row, 0, OUTPUT)
        m.execute(ARROW_BINDER, OBJECT, OUTPUT, 1)
        arrows[-1]['row'] = i
    assert all(c['length'] == (20 if c['terminal'] else 0) for c in clip_calls)
    del m.mocks[ARROW_MESH]
    del m.mocks[0xAA940C]
    layers = []
    source_index = 0
    for collection in (OBJECT + 0x14c, *branches):
        m.words(VECTOR, 0, 0, 0)
        m.execute(ROAD_PRODUCER, OBJECT, VECTOR, collection)
        begin, end, _ = m.read_words(VECTOR, 3)
        for at in range(begin, end, 4):
            strip = m.read_words(at, 1)[0]
            for texture, kind in ((0, 0), (1, 7), (2, None)):
                m.u.mem_write(MESH, bytes(0x168))
                if kind is None:
                    m.execute(BORDER_PASS, strip, MESH, 0, 0)
                else:
                    m.execute(STRIP_PASS, strip, kind, MESH, 0)
                result = mesh(m)
                if result['positions']:
                    layers.append(dict(source=source_index, texture=texture, **result))
            source_index += 1
    assert source_index == 3 + 2 * len(branches)
    centers = []
    for stage in range(5):
        # Actual caller builds position lists from the same prepared rows, then
        # invokes EA350C; no synthetic list construction or query receivers.
        m.execute(0x136DF38, OBJECT, 0, stage)
        centers.append(number(m.u.reg_read(m.regs[0])))
    return dict(clip_calls=clip_calls, arrows=arrows, layers=layers, centers=centers)


def fixture(cases, name="native_single_scenes", generator="emulate_p5092_exit_single_scene.py"):
    lines = ['/* Native full single-scene producers and route caller; generated by',
             ' * ' + generator + '; Pathfinder SHA256',
             ' * ' + PATHFINDER_SHA256 + '. */',
             '#include "exit_scene_native_types.h"',
             'static const native_exit_scene_t ' + name + '[] = {']
    for case in cases:
        lines.append('    { %d, %d, %d, %d, %.9ff, %.9ff, ' % (case['direction'], case['lanes'], len(case['arrows']), len(case['layers']), case.get('entrance', 0), case.get('outgoing', 0)) + c_values(case['centers']) + ', {' + ', '.join(map(str, case['directions'])) + '}, ' + str(case['recommended']) + ', {')
        for arrow in case['arrows']:
            lines.append('      { %d, %d, {' % (arrow['position'], len(arrow['body'])) +
                         ', '.join(c_values(p) for p in arrow['body']) + '}, ' + c_values(arrow['tip']) + ' },')
        lines.append('    }, {')
        for layer in case['layers']:
            assert len(layer['positions']) <= 272 and len(layer['indices']) <= 768
            lines.append('      { %d, %d, %d, %d, {' % (layer['source'], layer['texture'], len(layer['positions']), len(layer['indices'])) +
                         ', '.join(c_values(p) for p in layer['positions']) + '}, {' +
                         ', '.join(c_values(p) for p in layer['uvs']) + '}, {' +
                         ', '.join(map(str, layer['indices'])) + '} },')
        lines.append('    } },')
    return '\n'.join(lines + ['};', ''])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('library', type=Path)
    parser.add_argument('xml', type=Path)
    parser.add_argument('report', type=Path)
    parser.add_argument('fixture', type=Path)
    args = parser.parse_args()
    elf = SavedELF(args.library, PATHFINDER_SHA256)
    assert hashlib.sha256(args.xml.read_bytes()).hexdigest() == XML_SHA256
    assert elf.word(ROUTE_CALLER) == 0xE92D4FF0
    values = {e.attrib['name']: e for e in ET.parse(args.xml).getroot() if 'name' in e.attrib}
    offsets = bindings(elf)
    cases = [scene(elf, offsets, values, d, n) for d in (6, 7, 8, 9, 10) for n in (1, 2)]
    args.report.write_text(json.dumps(dict(library_sha256=PATHFINDER_SHA256, native_cases=cases), indent=2) + '\n')
    args.fixture.write_text(fixture(cases))
    print('OEM single scenes:', len(cases), 'complete road/marking and route-binder vectors')


if __name__ == '__main__':
    main()
