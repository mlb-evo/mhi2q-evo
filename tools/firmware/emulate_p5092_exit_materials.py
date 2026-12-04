#!/usr/bin/env python3
"""Capture saved ExitView strip widths/UV policy and inspect original RGB textures.

Local ARM only. Scalar width policy, gap getter, strip constructor, width-triplet
append and layer dispatch execute natively. Model/collection input is synthetic;
EA46F8 arguments are captured, then it executes to produce native positions/UVs. No identifier
parser, GPU, head-unit connection or complete navigation process is executed.
"""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import sys
import xml.etree.ElementTree as ET
import zlib

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.emulate_p5092_kdk_input import (
    PATHFINDER_SHA256, INPUT, OUTPUT, OBJECT, STACK,
)
from tools.firmware.emulate_p5092_exit_axis import machine, source_segment, IDENTITY
from tools.firmware.emulate_p5092_exit_center import bindings, word, number, XML_SHA256

TRIPLE_ARRAY = INPUT + 0x1000
CURVE = INPUT + 0x2000
POINTER_ARRAY = INPUT + 0x3000
STRIP_EMIT = 0xEA46F8
STRIP_DISPATCH = 0x13FF674
BORDER_DISPATCH = 0x13FF51C
STRIP_CONSTRUCTOR = 0x13FFCEC
APPEND_TRIPLE = 0x13FFC0C
WIDTH_POLICY = 0x136D67C
GAP_GETTER = 0xEB0668


def texture_summary(path):
    """Decode the original noninterlaced RGB8 PNG without extra host packages."""
    data = path.read_bytes()
    if data[:8] != b'\x89PNG\r\n\x1a\n':
        raise ValueError('Not a PNG')
    chunks = []
    offset = 8
    while offset < len(data):
        size = struct.unpack_from('>I', data, offset)[0]
        kind = data[offset + 4:offset + 8]
        chunk = data[offset + 8:offset + 8 + size]
        crc = struct.unpack_from('>I', data, offset + 8 + size)[0]
        assert zlib.crc32(kind + chunk) & 0xffffffff == crc
        chunks.append((kind, chunk))
        offset += size + 12
    header = dict(chunks)[b'IHDR']
    width, height, bits, color, compression, filtering, interlace = struct.unpack(
        '>IIBBBBB', header)
    assert (bits, color, compression, filtering, interlace) == (8, 2, 0, 0, 0)
    raw = zlib.decompress(b''.join(chunk for kind, chunk in chunks if kind == b'IDAT'))
    stride, prior, pixels = width * 3, bytes(width * 3), []
    offset = 0
    for y in range(height):
        filter_kind = raw[offset]
        row = bytearray(raw[offset + 1:offset + 1 + stride])
        offset += stride + 1
        for x in range(stride):
            left = row[x - 3] if x >= 3 else 0
            above = prior[x]
            upper_left = prior[x - 3] if x >= 3 else 0
            estimate = left + above - upper_left
            distances = [abs(estimate - item) for item in (left, above, upper_left)]
            paeth = (left, above, upper_left)[distances.index(min(distances))]
            prediction = (0, left, above, (left + above) // 2, paeth)[filter_kind]
            row[x] = (row[x] + prediction) & 255
        pixels.extend((x, y, tuple(row[x * 3:x * 3 + 3])) for x in range(width))
        prior = row
    colors = sorted(set(rgb for _, _, rgb in pixels))
    painted = [(x, y) for x, y, rgb in pixels if rgb != (34, 34, 34)]
    bbox = ([min(x for x, _ in painted), min(y for _, y in painted),
             max(x for x, _ in painted) + 1, max(y for _, y in painted) + 1]
            if painted else None)
    return dict(file=path.name, sha256=hashlib.sha256(data).hexdigest(),
                width=width, height=height, colors=[list(rgb) for rgb in colors],
                painted_bbox_exclusive=bbox, painted_pixels=len(painted))


def configure(m, values, offsets):
    m.floats(INPUT + 4, 1)
    for name in ('LaneWidth', 'BorderMarkingWidth', 'RoadPatternLength',
                 'BorderMarkingPatternLength', 'BetweenMarkingPatternLength'):
        m.floats(INPUT + offsets[name], float(values[name]['value']))


def width_policy(elf, values, offsets):
    cases = []
    for start_flag in range(3):
        for end_flag in range(3):
            m = machine(elf)
            configure(m, values, offsets)
            m.words(OBJECT + 4, INPUT)
            m.words(OUTPUT, POINTER_ARRAY, POINTER_ARRAY + 12, POINTER_ARRAY + 12)
            targets = [CURVE + 0x100 * i for i in range(3)]
            m.words(POINTER_ARRAY, *targets)
            triples = []

            def capture():
                target, left, right, kind = m.args()
                triples.append(dict(curve_index=targets.index(target),
                                    start_width=number(left), end_width=number(right),
                                    opaque_type=kind))
                m.ret()

            m.mocks[APPEND_TRIPLE] = capture
            m.words(STACK, end_flag, 0)
            m.execute(WIDTH_POLICY, OBJECT, OUTPUT, 1, start_flag)
            cases.append(dict(start_flag=start_flag, end_flag=end_flag, triples=triples))
    ordinary = cases[0]['triples']
    assert len(ordinary) == 3
    assert all(row['start_width'] == row['end_width'] == 16.5 and
               row['opaque_type'] == 0 for row in ordinary)
    return cases


def cross_section(elf, values, offsets, lane_count):
    m = machine(elf)
    configure(m, values, offsets)
    source_segment(m, CURVE, 0, 100, IDENTITY)
    m.words(CURVE + 0x40, 0, 1)
    lane = float(values['LaneWidth']['value'])
    m.execute(GAP_GETTER, INPUT, 0xff)
    gap = number(m.u.reg_read(m.regs[0]))
    pitch = lane + gap
    half_lane = lane * .5
    collection, lane_vector = INPUT + 0x7000, INPUT + 0x6000
    lane_records, lane_objects = INPUT + 0x5000, INPUT + 0x9000
    relations = INPUT + 0x8000
    m.words(OBJECT + 4, INPUT)
    m.words(collection + 0x28, 0, 0, lane_count - 1)
    m.words(lane_vector, lane_records, lane_records + lane_count * 32,
            lane_records + lane_count * 32)
    for i in range(lane_count):
        m.words(lane_records + i * 32, lane_objects + i * 32)
        position = lane_count - 1 - i
        m.floats(lane_records + i * 32 + 0xc, position)
        m.floats(lane_records + i * 32 + 0x10, position)
        if i + 1 < lane_count:
            # Native relation ABI: signed width, axis range, opaque relation type,
            # lane index. Type2 is the case that produces strip type7.
            m.words(relations + i * 20, word(-1), 0, 1, 2, i)
    m.words(OBJECT + 8 + 0x80, relations, relations + (lane_count - 1) * 20,
            relations + (lane_count - 1) * 20)
    m.mocks.update({
        0x1368FEC: lambda: m.ret(lane_vector),
        0x137B820: lambda: m.ret(1),
        0x137B128: lambda: m.ret(CURVE),
        0x137B5CC: lambda: m.ret(0),
        0x137A778: lambda: m.ret(0),
        0x137A790: lambda: m.ret(1),
    })
    m.execute(0x1370CEC, OBJECT, OUTPUT, collection)
    pointer, end, _ = m.read_words(OUTPUT, 3)
    assert end - pointer == 4
    strip = m.read_words(pointer, 1)[0]
    pointer, count = m.read_words(strip + 0x40, 2)
    triples = [dict(start_width=number(a), end_width=number(b), opaque_type=t)
               for a, b, t in (m.read_words(pointer + i * 12, 3) for i in range(count))]
    assert [row['opaque_type'] for row in triples] == [i % 2 * 7 for i in range(2 * lane_count - 1)]
    initial = (lane_count - 1) * pitch + half_lane
    assert list(map(number, m.read_words(strip + 0x58, 2))) == [initial, initial]
    m.execute(0xEAF8C4, CURVE, word(half_lane), word(half_lane), INPUT + 0xb000)
    shifted_start = list(struct.unpack('<fff', m.u.mem_read(INPUT + 0xb004, 12)))
    assert shifted_start == [half_lane, 0, 0]
    calls = []

    def capture():
        _, _, start_before, end_before = m.args()
        stack = m.read_words(m.u.reg_read(m.sp), 5)
        params = bytes(m.u.mem_read(stack[3], 44))
        floats = struct.unpack('<11f', params)
        calls.append(dict(
            lower=[number(start_before), number(end_before)],
            upper=[number(stack[1]), number(stack[2])],
            pattern_length=floats[0], scalar_04=floats[1], scalar_08=floats[2],
            scalar_0c=floats[3], scalar_10=floats[4],
            flag_18=params[0x18], mode_1c=struct.unpack_from('<I', params, 0x1c)[0],
            flag_20=params[0x20], flag_21=params[0x21],
            scalar_24=floats[9], scalar_28=floats[10]))
        m.ret()

    mesh_address = INPUT + 0xa000
    m.mocks[STRIP_EMIT] = capture
    m.execute(STRIP_DISPATCH, strip, 0, mesh_address, 0)
    road = list(calls)
    calls.clear()
    m.execute(STRIP_DISPATCH, strip, 7, mesh_address, 0)
    between = list(calls)
    calls.clear()
    m.execute(BORDER_DISPATCH, strip, mesh_address, 0, 0)
    borders = list(calls)
    assert len(road) == lane_count and len(between) == lane_count - 1 and len(borders) == 2
    for i, row in enumerate(road):
        assert row['lower'] == [initial - lane - i * pitch] * 2
        assert row['upper'] == [initial - i * pitch] * 2
    assert all(row['upper'][0] - row['lower'][0] == gap for row in between)
    assert all(row['upper'][0] - row['lower'][0] == 2.5 for row in borders)
    m.mocks.pop(STRIP_EMIT)
    meshes = {}
    for label, dispatch in (('road', 0), ('between_type7', 7), ('borders', None)):
        m.u.mem_write(mesh_address, bytes(0x168))
        if dispatch is None:
            m.execute(BORDER_DISPATCH, strip, mesh_address, 0, 0)
        else:
            m.execute(STRIP_DISPATCH, strip, dispatch, mesh_address, 0)
        attributes = {}
        for field, offset, stride in (('positions', 0x48, 3), ('uvs', 0x80, 2)):
            pointer, count = m.read_words(mesh_address + offset, 2)
            assert count < 1000 and count % stride == 0
            raw = bytes(m.u.mem_read(pointer, count * 4)) if count else b''
            attributes[field] = [list(row) for row in struct.iter_unpack('<' + 'f' * stride, raw)]
        meshes[label] = attributes
    if lane_count > 1:
        assert meshes['between_type7']['uvs'][:4] == [
            [0, 0], [0, 3.3333332538604736], [1, 0], [1, 3.3333332538604736]]
    return dict(lanes=lane_count, triples=triples, lane_pitch=pitch,
                source_offset=initial, positive_offset_start=shifted_start,
                road=road, between_type7=between, borders=borders, native_meshes=meshes,
                synthetic_relations=dict(signed_width=-1, axis_range=[0, 1], opaque_type=2))


def inspect(elf, xml):
    if hashlib.sha256(xml.read_bytes()).hexdigest() != XML_SHA256:
        raise ValueError('Changed original ExitView XML')
    for address, expected in ((WIDTH_POLICY, 0xE92D4FF0),
                              (STRIP_CONSTRUCTOR, 0xE92D0FF0),
                              (STRIP_DISPATCH, 0xE92D47F0),
                              (BORDER_DISPATCH, 0xE92D40F0)):
        assert elf.word(address) == expected, hex(address)
    values = {e.attrib['name']: e.attrib for e in ET.parse(xml).getroot()
              if 'name' in e.attrib}
    offsets = bindings(elf)
    return dict(library_sha256=elf.sha256, xml_sha256=XML_SHA256, scope=__doc__,
                width_policy_cases=width_policy(elf, values, offsets),
                ordinary_cross_sections=[cross_section(elf, values, offsets, n)
                                         for n in range(1, 9)],
                original_textures=[texture_summary(xml.parent / (name + '_210x153.png'))
                                   for name in ('road', 'dash', 'solid', 'border')],
                limitations=[
                    'Actual cross-section producer and marking predicate execute with synthetic lane/relation descriptors; identifier parser not executed',
                    'Opaque layer types are recorded without inventing broader protocol meanings',
                    'Strip emitter captured then executed for native position/UV arrays; GPU filtering and complete material upload not executed',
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
    print('OEM ExitView: nine width policies, eight ordinary cross-sections and four RGB textures passed')


if __name__ == '__main__':
    main()
