#!/usr/bin/env python3
"""Bounded native ARM checks for the real Baltic PSF sample; no HU access."""

import math
from pathlib import Path
import struct

from tools.firmware.emulate_p5092_kdk_input import MEMORY, PATHFINDER_SHA256, STACK, STOP
from tools.firmware.emulate_p5092_kdk_geometry import GeometryMachine
from tools.firmware.inspect_p5092_wireless_path import SavedELF

# Hash-pinned P5092 code addresses and private emulation ABI.
LZMA_DECODE = 0x29a148
SET_BYTE = 0x291288
SET_HALFWORD = 0x290f78
GET_GEOMETRY_CONFIG = 0x27a614
GET_HEADER_CONFIG = 0x27a64c
GEOMETRY_CONSTRUCTOR = 0x27ac5c
ATTRIBUTE_RECORD = 0x152b6a4
START_NODE_ID = 0x152b674
END_NODE_ID = 0x152b644
WALK_SUBEDGES = 0x152bb10
BUILD_POINTS = 0x9a2270
DECODE_ROAD_CATEGORY = 0x99e86c
KDK_ROAD_CLASS = 0xad99cc
CLASS_REFERENCE = MEMORY + 0xe000
CATEGORY_GROUP_SHIFT = 29
CATEGORY_GROUP_COUNT = 8
CATEGORY_COLLECTION_START = 0xc0
CATEGORY_CONTEXT_EDGE_ID = 0x1c
CATEGORY_CONTEXT_GEOMETRY_ENTRY = 0x48
LOAD_GEOMETRY = 0x15341a4
LOAD_ATTRIBUTES = 0x1534374
SQRT = 0x701c0
EXP = 0x6f1c4
ATAN = 0x6ff20
SIN_PHASE = 0x6ff98
ROOT = MEMORY + 0x100
RECEIVER = MEMORY + 0x1000
VTABLE = MEMORY + 0x1100
HEADER_CONFIG = MEMORY + 0x2000
SCHEMA = MEMORY + 0x3000
METADATA = MEMORY + 0x4000
NAV_OBJECT = MEMORY + 0x8000
CONTEXT = MEMORY + 0xa000
EDGE = MEMORY + 0xb000
RANGES = MEMORY + 0xf000
CALLBACK_BEGIN = MEMORY + 0x1d000
CALLBACK_RECORD = MEMORY + 0x1d004
CALLBACK_END = MEMORY + 0x1d008
PSF_LZMA_MAX_STEPS = 30000000
DESCRIPTOR_BYTES = 0x5c
PINNED_WORDS = {
    LZMA_DECODE: 0xe92d41f0,
    SET_HALFWORD: 0xe92d4010,
    SET_BYTE: 0xe92d4070,
    0x2910b0: 0xe1c040b8,  # property 1 -> header stride +8
    0x29108c: 0xe1c040b0,  # property 114 -> geometry table offset
    0x152b6fc: 0xe1d220b8,  # header record stride
    0x152bb60: 0xe3110002,  # packed offset-table selection
    0x9a23a4: 0xe5d7b015,  # coordinate multiplier from actual cluster
    BUILD_POINTS: 0xe92d4ff0,
    DECODE_ROAD_CATEGORY: 0xe52d4004,
    0x99e894: 0xe20cc007,  # category low three bits, not subedge flags
    0x99e8ec: 0xe583220c,  # decoded primary category
    KDK_ROAD_CLASS: 0xe92d4070,
    0xad99fc: 0xeb0f1461,  # original enum conversion
    0xad9a24: 0xeb0f1457,
}


def verify_road_class_mapping(pathfinder):
    """Exhaust all header bytes, ID groups and empty/nonempty collection states.

    Execute the original decoder and both enum conversions, including the
    unknown-category trace gate. No road-category or enum-converter mocks.
    """
    from tools.firmware.inspect_p5092_psf_roads import (
        KDK_UNKNOWN_ROAD_CLASS, ROAD_CATEGORY_MASK, UNKNOWN_ROAD_CATEGORY,
    )
    elf = SavedELF(pathfinder, PATHFINDER_SHA256)
    for address, word in PINNED_WORDS.items():
        if elf.word(address) != word:
            raise ValueError('Changed PSF reader instruction at %#x' % address)
    m = GeometryMachine(elf)
    m.words(CONTEXT, EDGE)
    m.words(CONTEXT + CATEGORY_CONTEXT_GEOMETRY_ENTRY, METADATA)
    m.words(CLASS_REFERENCE, EDGE)
    count = 0
    for header in range(256):
        m.u.mem_write(METADATA, bytes([header]))
        category = header & ROAD_CATEGORY_MASK
        expected = KDK_UNKNOWN_ROAD_CLASS if category == UNKNOWN_ROAD_CATEGORY else category
        for group in range(CATEGORY_GROUP_COUNT):
            m.words(CONTEXT + CATEGORY_CONTEXT_EDGE_ID, group << CATEGORY_GROUP_SHIFT)
            for present in (False, True):
                m.words(EDGE + CATEGORY_COLLECTION_START, RANGES, RANGES + (4 if present else 0))
                m.execute(DECODE_ROAD_CATEGORY, NAV_OBJECT, CONTEXT)
                m.execute(KDK_ROAD_CLASS, NAV_OBJECT, CLASS_REFERENCE)
                if m.u.reg_read(m.regs[0]) != expected:
                    raise ValueError('Native road category depends on an unhandled input')
                count += 1
    return {'pathfinder_sha256': elf.sha256, 'native_category_fixtures_equal': count,
            'scope': 'All 256 geometry header bytes, eight ID groups and both collection-presence states.',
            'unknown_category': UNKNOWN_ROAD_CATEGORY, 'unknown_kdk_class': KDK_UNKNOWN_ROAD_CLASS,
            'mocks': ['trace disabled; unused CRT/string runtime']}


def verify(pathfinder, report, properties, expected_schema, attributes, geometry, basic=None):
    elf = SavedELF(pathfinder, PATHFINDER_SHA256)
    for address, word in PINNED_WORDS.items():
        if elf.word(address) != word:
            raise ValueError('Changed PSF reader instruction at %#x' % address)
    m = GeometryMachine(elf)

    def unary_double(function):
        value = struct.unpack('<d', struct.pack('<II', *m.args()[:2]))[0]
        lo, hi = struct.unpack('<II', struct.pack('<d', function(value)))
        m.u.reg_write(m.regs[1], hi)
        m.ret(lo)

    for address, function in ((SQRT, math.sqrt), (EXP, math.exp), (ATAN, math.atan)):
        m.mocks[address] = lambda function=function: unary_double(function)
    m.mocks[SIN_PHASE] = lambda: unary_double({0: math.sin, 1: math.cos}[m.args()[2]])
    m.words(ROOT, 0, ROOT + 8)
    m.mocks[GET_GEOMETRY_CONFIG] = lambda: m.ret(SCHEMA)
    m.mocks[GET_HEADER_CONFIG] = lambda: m.ret(HEADER_CONFIG)
    m.execute(GEOMETRY_CONSTRUCTOR, SCHEMA)
    from tools.firmware.inspect_p5092_psf_roads import (
        GEOMETRY_FIELDS, GEOMETRY_SCALAR_BYTES, HEADER_STRIDE_KEY,
    )
    for key in (HEADER_STRIDE_KEY, *GEOMETRY_FIELDS):
        width, value = properties[key]
        m.execute({1: SET_BYTE, 2: SET_HALFWORD}[width], ROOT, key, value)
    if bytes(m.u.mem_read(SCHEMA, GEOMETRY_SCALAR_BYTES)) != expected_schema[:GEOMETRY_SCALAR_BYTES]:
        raise ValueError('Native/Python geometry schema mismatch')
    stride = m.read_words(HEADER_CONFIG + 8, 1)[0] & 0xffff
    if stride != properties[HEADER_STRIDE_KEY][1]:
        raise ValueError('Native/Python header stride mismatch')

    if basic is None:
        basic = Path(report['source']).read_bytes()
    for key, expanded in (('attributes', attributes), ('geometry', geometry)):
        offset, size, _ = report['blocks'][key]
        packed = basic[offset:offset + size]
        m.u.reg_write(m.regs[0], size + len(expanded))
        m.allocate()
        buffer = m.u.reg_read(m.regs[0])
        m.u.mem_write(buffer, packed)
        m.words(RANGES, len(expanded))
        m.u.reg_write(m.sp, STACK)
        m.u.reg_write(m.lr, STOP)
        for register, value in zip(m.regs, (buffer, size, buffer + size, RANGES)):
            m.u.reg_write(register, value)
        m.u.emu_start(LZMA_DECODE, STOP, count=PSF_LZMA_MAX_STEPS)
        if m.u.reg_read(m.pc) != STOP:
            raise ValueError('PSF LZMA instruction budget exceeded')
        if m.u.reg_read(m.regs[0]) != 1 or m.read_words(RANGES, 1)[0] != len(expanded):
            raise ValueError('Native LZMA decode failed')
        if bytes(m.u.mem_read(buffer + size, len(expanded))) != expanded:
            raise ValueError('Native/liblzma expanded bytes mismatch')

    def reserve(size):
        m.u.reg_write(m.regs[0], size)
        m.allocate()
        return m.u.reg_read(m.regs[0])

    geometry_address = reserve(len(geometry))
    attributes_address = reserve(len(attributes))
    max_points = max(len(edge['points']) for edge in report['edges'])
    max_subedges = max(len(edge['subrecord_offsets']) for edge in report['edges'])
    point_bytes = (max_points + 2) * struct.calcsize('<ii')
    distance_bytes = (max_points + 2) * struct.calcsize('<I')
    range_bytes = max_subedges * struct.calcsize('<HH')
    descriptor_bytes = max_subedges * DESCRIPTOR_BYTES
    points_address = reserve(point_bytes)
    distances_address = reserve(distance_bytes)
    ranges_address = reserve(range_bytes)
    descriptors_address = reserve(descriptor_bytes)
    m.u.mem_write(geometry_address, geometry)
    m.u.mem_write(attributes_address, attributes)
    m.words(METADATA, HEADER_CONFIG, SCHEMA)
    m.words(RECEIVER, VTABLE)
    m.words(VTABLE, CALLBACK_BEGIN, CALLBACK_RECORD, CALLBACK_END)
    records = []

    def load(pointer):
        output, _, cluster, _ = m.args()
        if cluster != report['cluster_id']:
            raise ValueError('Native reader requested another cluster')
        m.words(output, pointer, METADATA)
        m.ret(output)

    def receive():
        records.append(m.args()[2] - geometry_address)
        m.ret(1)

    m.mocks[LOAD_GEOMETRY] = lambda: load(geometry_address)
    m.mocks[LOAD_ATTRIBUTES] = lambda: load(attributes_address)

    def begin():
        from unicorn.arm_const import UC_ARM_REG_R9
        if m.u.reg_read(UC_ARM_REG_R9) != geometry_address + edge['road_style']['geometry_entry_offset']:
            raise ValueError('Native/Python geometry entry selection mismatch')
        m.ret(1)

    m.mocks[CALLBACK_BEGIN] = begin
    m.mocks[CALLBACK_RECORD] = receive
    m.mocks[CALLBACK_END] = lambda: m.ret()
    attr_start = struct.unpack_from('<H', attributes)[0] & 0x7fff
    for edge in report['edges']:
        index, edge_id = edge['index'], edge['edge_id']
        m.execute(ATTRIBUTE_RECORD, NAV_OBJECT, edge_id)
        attr_pointer = m.u.reg_read(m.regs[0])
        if attr_pointer != attributes_address + attr_start + index * stride:
            raise ValueError('Native/Python attribute record selection mismatch')
        for function, expected in zip((START_NODE_ID, END_NODE_ID), edge['node_ids']):
            m.execute(function, NAV_OBJECT, edge_id, attr_pointer)
            if m.u.reg_read(m.regs[0]) != expected:
                raise ValueError('Native/Python node ID mismatch')
        records.clear()
        m.execute(WALK_SUBEDGES, NAV_OBJECT, edge_id, RECEIVER)
        if m.u.reg_read(m.regs[0]) != 1 or records != edge['subrecord_offsets']:
            raise ValueError('Native/Python subedge selection mismatch')
        m.words(CONTEXT, EDGE)
        m.words(CONTEXT + CATEGORY_CONTEXT_EDGE_ID, edge_id)
        m.words(CONTEXT + CATEGORY_CONTEXT_GEOMETRY_ENTRY,
                geometry_address + edge['road_style']['geometry_entry_offset'])
        # Collection presence is independently exhausted above; no optional
        # attribute/collection loader is claimed here.
        m.words(EDGE + CATEGORY_COLLECTION_START, 0, 0)
        m.words(CLASS_REFERENCE, EDGE)
        m.execute(DECODE_ROAD_CATEGORY, NAV_OBJECT, CONTEXT)
        m.execute(KDK_ROAD_CLASS, NAV_OBJECT, CLASS_REFERENCE)
        if m.u.reg_read(m.regs[0]) != edge['road_style']['kdk_road_class']:
            raise ValueError('Native/Python KDK road class mismatch for %#x: %d != %d' %
                             (edge_id, m.u.reg_read(m.regs[0]), edge['road_style']['kdk_road_class']))
        m.words(EDGE + 0x10, points_address, points_address, points_address + point_bytes)
        m.words(CONTEXT, EDGE, distances_address, distances_address, distances_address + distance_bytes)
        m.words(CONTEXT + 0x10, ranges_address, ranges_address, ranges_address + range_bytes)
        m.words(CONTEXT + 0x30, METADATA)
        m.words(CONTEXT + 0x38, geometry_address)
        m.words(CONTEXT + 0x44, attr_pointer)
        m.u.mem_write(descriptors_address, bytes(len(records) * DESCRIPTOR_BYTES))
        for subindex, offset in enumerate(records):
            m.words(descriptors_address + subindex * DESCRIPTOR_BYTES, geometry_address + offset)
        end = descriptors_address + len(records) * DESCRIPTOR_BYTES
        if end > descriptors_address + descriptor_bytes:
            raise ValueError('Subedge descriptor capacity exceeded')
        m.words(CONTEXT + 0x50, descriptors_address, end, end)
        m.execute(BUILD_POINTS, NAV_OBJECT, CONTEXT)
        if m.u.reg_read(m.regs[0]) != 1:
            raise ValueError('Native point builder failed')
        begin, end, capacity = m.read_words(EDGE + 0x10, 3)
        if not begin <= end <= capacity or end - begin > point_bytes:
            raise ValueError('Invalid native point output')
        native = [list(point) for point in struct.iter_unpack('<ii', m.u.mem_read(begin, end - begin))]
        if native != edge['points']:
            raise ValueError('Native/Python polyline mismatch for edge %d' % edge['index'])
    return {'pathfinder_sha256': elf.sha256, 'lzma_blocks_equal': 2,
            'schema_properties_equal': len(GEOMETRY_FIELDS) + 1,
            'attribute_records_equal': report['edge_count'],
            'geometry_entries_equal': report['edge_count'],
            'kdk_road_classes_equal': report['edge_count'],
            'subedge_records_equal': report['subedge_count'],
            'endpoint_ids_equal': report['edge_count'] * 2,
            'polyline_points_equal': report['point_count'],
            'mocks': ['cluster-cache lookup', 'subedge collection receiver',
                      'C allocation/memory/math', 'unused trace/string runtime'],
            'not_verified': ['general directory/spatial lookup', 'other PSF index trees',
                             'unloaded foreign targets', 'CarPlay matching', 'live navigation']}
