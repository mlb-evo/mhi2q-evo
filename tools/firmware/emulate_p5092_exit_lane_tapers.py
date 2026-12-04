#!/usr/bin/env python3
"""Execute saved OEM edge-lane opening/closing road producers and route binders.

Inputs explicitly provide prepared-row endpoint positions and native width
flags. Actual queries, width policy, relations, strips, UV dispatch and arrows
execute. This does not establish a CarPlay/PSF source for those transitions or
OEM identifier preprocessing, GPU pixels or live admission. No HU connection.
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
from tools.firmware import emulate_p5092_exit_single_scene as single
from tools.firmware.emulate_p5092_exit_axis_layout import (
    configure, model, bindings, PATHFINDER_SHA256, INPUT, OUTPUT, OBJECT, STACK,
    IDENTITY, AXES, LANE_RECORDS, COLLECTION_INIT, END_FRAME, MATRIX, FIRST_AXIS,
)
from tools.firmware.emulate_p5092_exit_center import XML_SHA256, word, number
from tools.firmware.emulate_p5092_exit_curves import c_values

# Saved local ABI, not external protocol enums. Border is a separate dispatch.
KINDS = (0, 1, 2, 3, 4, 7, 8)
BORDER_KIND = 11  # fixture-only label for BORDER_PASS, not a native strip type


def scene(elf, offsets, values, lanes, edge, opening, direction=8, lane_positions=None):
    m = configure(elf, offsets, values)
    model(m, 0, direction, 0)
    for name, element in values.items():
        if name in offsets and element.tag in ('visibility', 'bool'):
            m.u.mem_write(INPUT + offsets[name], bytes([int(element.attrib['value'])]))
    descriptor, records = OBJECT + 0x20, INPUT + 0xa080
    m.words(INPUT + 0xa000, direction)
    m.words(descriptor + 8, INPUT + 0xa000, INPUT + 0xa004, INPUT + 0xa004)
    m.words(descriptor + 0x1c, records, records + lanes * 20, records + lanes * 20)
    m.words(OBJECT + 8 + 0x50, LANE_RECORDS, LANE_RECORDS + lanes * 32, LANE_RECORDS + lanes * 32)
    positions = [[float(i), float(i)] for i in range(lanes)]
    physical = lanes - 1 if edge == 1 else 0
    neighbor = physical - 1 if edge == 1 else 1
    positions[physical][0 if opening else 1] = float(neighbor)
    if lane_positions is not None:
        assert len(lane_positions) == lanes and all(len(p) == 2 for p in lane_positions)
        positions = [list(p) for p in lane_positions]
    flags = [[0, 0] for _ in range(lanes)]
    flags[physical][0 if opening else 1] = edge
    for i in range(lanes):
        p = lanes - 1 - i
        m.u.mem_write(records + i * 20, bytes(20))
        m.words(records + i * 20 + 4, direction)
        m.words(LANE_RECORDS + i * 32, records + i * 20)
        m.floats(LANE_RECORDS + i * 32 + 0xc, *positions[p])
        m.words(LANE_RECORDS + i * 32 + 0x14, *flags[p])
        if i + 1 < lanes:
            taper_boundary = p == physical or p - 1 == physical
            start, end = ((2, 4) if opening else (0, 1)) if taper_boundary else (0, 4)
            m.words(single.RELATIONS + i * 20, word(-1), start, end, 2, i)
    m.words(OBJECT + 8 + 0x80, single.RELATIONS, single.RELATIONS + (lanes - 1) * 20,
            single.RELATIONS + (lanes - 1) * 20)
    for collection in (OBJECT + 0xa4, OBJECT + 0x14c, AXES):
        m.execute(COLLECTION_INIT, collection)
    m.words(STACK, *[word(v) for v in IDENTITY[3:]])
    m.execute(0x136D914, OBJECT, *[word(v) for v in IDENTITY[:3]])
    m.execute(0x137A74C, OBJECT + 0x14c)
    m.execute(END_FRAME, m.u.reg_read(m.regs[0]), MATRIX, word(1))
    frame = list(struct.unpack('<16f', m.u.mem_read(MATRIX, 64)))
    m.words(STACK, *[word(v) for v in frame[1:]])
    m.execute(FIRST_AXIS, OBJECT, AXES, direction, word(frame[0]))
    m.words(OBJECT + 0x184, AXES, AXES + 0x38, AXES + 0x38)
    from tools.firmware.emulate_p5092_exit_axis_layout import rows as source_rows
    native_sources = source_rows(m, OBJECT + 0x14c) + source_rows(m, AXES)
    arrows = []

    def capture():
        params = m.args()[1]
        pointer, count = m.read_words(params + 8, 2)
        assert count < 128
        arrows.append(dict(body=[list(p) for p in struct.iter_unpack('<fff', m.u.mem_read(pointer, count * 12))],
                           tip=list(struct.unpack('<fff', m.u.mem_read(params + 0x20, 12)))))
        m.ret()

    m.mocks[single.ARROW_MESH] = capture
    m.mocks[0xAA940C] = lambda: m.ret()
    for i in range(lanes):
        m.words(OUTPUT, 0, 0, 0)
        m.words(STACK, 1)
        before = len(arrows)
        m.execute(single.ROUTE_CALLER, OBJECT, LANE_RECORDS + i * 32, 0, OUTPUT)
        m.execute(single.ARROW_BINDER, OBJECT, OUTPUT, 1)
        assert len(arrows) == before + 1
        arrows[-1]['position'] = lanes - 1 - i
    del m.mocks[single.ARROW_MESH]
    del m.mocks[0xAA940C]
    layers, source = [], 0
    for collection in (OBJECT + 0x14c, AXES):
        m.words(single.VECTOR, 0, 0, 0)
        m.execute(single.ROAD_PRODUCER, OBJECT, single.VECTOR, collection)
        begin, end, _ = m.read_words(single.VECTOR, 3)
        for at in range(begin, end, 4):
            strip = m.read_words(at, 1)[0]
            for kind in (*KINDS, BORDER_KIND):
                m.u.mem_write(single.MESH, bytes(0x168))
                if kind == BORDER_KIND:
                    m.execute(single.BORDER_PASS, strip, single.MESH, 0, 0)
                else:
                    m.execute(single.STRIP_PASS, strip, kind, single.MESH, 0)
                layer = single.mesh(m)
                if layer['positions']:
                    layers.append(dict(source=source, kind=kind, **layer))
            source += 1
    assert source == 5
    centers = []
    for stage in range(5):
        m.execute(0x136DF38, OBJECT, 0, stage)
        centers.append(number(m.u.reg_read(m.regs[0])))
    return dict(lanes=lanes, edge=edge, opening=opening, direction=direction,
                positions=positions, flags=flags, centers=centers, layers=layers, arrows=arrows, sources=native_sources)


def fixture(rows):
    lines = ['/* Independent saved ARM road/width/UV/arrow outputs; generated by',
             ' * emulate_p5092_exit_lane_tapers.py. SHA256 ' + PATHFINDER_SHA256 + '. */',
             'static const native_lane_taper_t native_lane_tapers[] = {']
    for r in rows:
        lines.append('    {%d, %d, %d, %d, ' % (r['lanes'], r['edge'], r['opening'], r['direction']) + c_values(r['centers']) + ', {' + ', '.join(c_values(p) for p in r['positions']) + '}, {')
        for a in r['arrows']:
            lines.append('      {%d, %d, {' % (a['position'], len(a['body'])) + ', '.join(c_values(p) for p in a['body']) + '}, ' + c_values(a['tip']) + '},')
        lines.append('    }, %d, {' % len(r['layers']))
        for l in r['layers']:
            assert len(l['positions']) <= 306 and len(l['indices']) <= 864
            lines.append('      {%d, %d, %d, %d, {' % (l['source'], l['kind'], len(l['positions']), len(l['indices'])) + ', '.join(c_values(p) for p in l['positions']) + '}, {' + ', '.join(c_values(p) for p in l['uvs']) + '}, {' + ', '.join(map(str, l['indices'])) + '}},')
        lines.append('    }},')
    return '\n'.join(lines + ['};', ''])


def identifier_scenes(elf, offsets, values):
    # Synthetic identifiers in the recovered stock grammar. The actual native
    # parser/preparer supplies centered positions; they are not assumed here.
    from tools.firmware.emulate_p5092_exit_identifier import run
    cases = (
        ('80-0801-0811-1821', 1, True),
        ('80-0801-1811-1821', 2, True),
        ('80-0801-1801-2811', 1, False),
        ('80-0801-1811-2811', 2, False),
    )
    result = []
    for identifier, edge, opening in cases:
        decoded = run(elf, identifier)
        assert decoded['result'] == 1 and len(decoded['legs']) == 1
        prepared = decoded['prepared'][0]
        positions = [(p['entrance'], p['outgoing']) for p in reversed(prepared)]
        row = scene(elf, offsets, values, len(prepared), edge, opening, 8, positions)
        row['identifier'] = identifier
        row['identifier_prepared'] = prepared
        assert row['flags'] == [[p['entrance_width'], p['outgoing_width']] for p in reversed(prepared)]
        result.append(row)
    return result


def offset_cases(elf):
    from tools.firmware.emulate_p5092_exit_axis import machine, source_segment
    from tools.firmware.emulate_p5092_exit_curve_clipping import points
    result = []
    offset_curve = 0xEAF8C4
    for angle in (-90, -45, 45, 90):
        for start, end in [(v, v) for v in (-150, -129, -107.5, -86, 0, 86, 107.5, 129, 150)] + [(0, 129), (129, 0), (0, -129), (-129, 0), (-129, 129), (129, -129)]:
            m = machine(elf)
            frame = list(IDENTITY)
            frame[7] = 116
            source_segment(m, INPUT + 0x2000, 0, 151, frame, angle)
            m.execute(offset_curve, INPUT + 0x2000, word(start), word(end), OUTPUT)
            result.append(dict(start=start, end=end, source=points(m, INPUT + 0x2000), result=points(m, OUTPUT)))
    return result


def offset_fixture(rows):
    lines = ['static const struct { float start, end, source[4][3], result[4][3]; } native_wide_offsets[] = {']
    for r in rows:
        lines.append('    {%s, %s, {' % (format(r['start'], '.9e') + 'f', format(r['end'], '.9e') + 'f') + ', '.join(c_values(p) for p in r['source']) + '}, {' + ', '.join(c_values(p) for p in r['result']) + '}},')
    return '\n'.join(lines + ['};', ''])


def main():
    p = argparse.ArgumentParser(description=__doc__)
    for name in ('library', 'xml', 'report', 'fixture'):
        p.add_argument(name, type=Path)
    args = p.parse_args()
    elf = SavedELF(args.library, PATHFINDER_SHA256)
    assert hashlib.sha256(args.xml.read_bytes()).hexdigest() == XML_SHA256
    values = {e.attrib['name']: e for e in ET.parse(args.xml).getroot() if 'name' in e.attrib}
    offsets = bindings(elf)
    rows = [scene(elf, offsets, values, n, edge, opening, d)
            for n in (2, 3, 8) for edge in (1, 2) for opening in (True, False) for d in (6, 8, 10)]
    rows.extend(identifier_scenes(elf, offsets, values))
    offsets_wide = offset_cases(elf)
    args.report.write_text(json.dumps(dict(library_sha256=PATHFINDER_SHA256, cases=rows, wide_offsets=offsets_wide), indent=2) + '\n')
    args.fixture.write_text(fixture(rows) + offset_fixture(offsets_wide))
    print('OEM edge-lane taper scenes:', len(rows), 'road/UV/index and arrow vectors')


if __name__ == '__main__':
    main()
