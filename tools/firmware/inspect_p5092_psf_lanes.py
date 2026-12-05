#!/usr/bin/env python3
"""Audit lane attributes in the pinned Baltic Basic with saved P5092 ARM.

Offline research only. Connection fields retain native numeric roles; implicit
references require a routing cache and are deliberately unresolved. No live
scene admission, CarPlay recommendation inference or head-unit access.
"""
import argparse
from collections import Counter
import json
from pathlib import Path
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.inspect_p5092_psf_roads import (
    SCALAR_TYPES, ARRAY_TYPES, GEOMETRY_FIELDS, HEADER_STRIDE_KEY,
    CLUSTER_FLAGS_OFFSET, EDGE_COUNT_OFFSET, SUB_START_NODE, SUB_END_NODE,
    WIDE_COORDINATES, header, geometry_schema, region, u16, u32, digest,
    decompress, road_indices, subrecords,
)
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.emulate_p5092_kdk_input import (
    PATHFINDER_SHA256, INPUT, OUTPUT, OBJECT, STACK, STOP,
)
from tools.firmware.emulate_p5092_kdk_geometry import GeometryMachine

# Saved 2027.1 Basic is distinct from the earlier P450 road fixture.
LANE_BASIC_SHA256 = '524a6f52e0ce7b036614a440c4629a004c7f2c6c414f15b05b5965882e876c1b'
# Additional scalar geometry-configuration fields, independently bound by the
# native metadata setter's dispatch table. The original road reader needs only
# its earlier prefix; this audit also walks lane and other subedge extensions.
EXTENSION_FIELDS = {189: 0x13, 212: 0x12, 333: 0x14, 334: 0x15,
                    336: 0x16, 337: 0x17, 364: 0x18}
META_STRING_ARRAY = 0xE00
LANE_MASK, LANE_UNKNOWN = 7, 255
EXT_KIND_MASK, EXT_MORE = 0x7F, 0x80
EXT_CONNECTIVITY, EXT_LANE_NUMBERS = 3, 13
SUB_FINAL, SUB_EXTENSION_PRESENT = 0x80, 0x80
SUB_LANE_NUMBER_OFFSET = 1
EXT_LANE_NUMBERS_BYTES = 3
CONNECTION_SIZE_OFFSET, CONNECTION_MASKS_OFFSET = 1, 3
CONNECTION_ROW_COUNT_OFFSET, CONNECTION_RANGES_OFFSET = 7, 8
CONNECTION_NIBBLE_SHIFT, CONNECTION_NIBBLE_MASK = 4, 15
CONNECTION_FLAG_INVERT_A, CONNECTION_FLAG_EXPLICIT = 1, 2
CONNECTION_FLAG_SECONDARY, CONNECTION_FLAG_D = 4, 8
SIZE_FUNCTION = 0x14E3104
ATTRIBUTE_CONSTRUCTOR, ATTRIBUTE_READER = 0x142EAF4, 0x2E1CFC
COUNTS_READY = 0x2E2270  # Before other attributes and extension overrides.
CONNECTION_BEGIN, CONNECTION_END = 0x2E7350, 0x2E36EC
CONNECTION_LOOKUP = 0x2CFF70
CONNECTION_HEADER_BYTES, CONNECTION_ROW_BYTES = 9, 2
CONNECTION_REFERENCE_BYTES = 4
NATIVE_PIC_BASE = 0x173CD30
NATIVE_LANE_GATE_LOAD, NATIVE_MODULE_LITERAL = 0x2E6950, 0x2E2CDC
META_BYTE_SETTER, META_HALF_SETTER = 0x291288, 0x290F78
GET_GEOMETRY_CONFIG = 0x27A614
ROOT = INPUT + 0x800
CONFIG = INPUT + 0x5000
SCHEMA = INPUT + 0x5100
HEADER_CONFIG = INPUT + 0x5200
MAX_EXTENSIONS = 32  # Host audit bound, not a wire maximum.
MAX_NATIVE_ROWS = 255
SAMPLE_LEAVES_PER_GROUP = 12


def metadata(data):
    """Typed prefix through required extension sizes, never a full PSF schema."""
    required = set(GEOMETRY_FIELDS) | set(EXTENSION_FIELDS) | {HEADER_STRIDE_KEY}
    scalars, arrays, offset = {}, {}, 0
    while not required <= scalars.keys():
        key, kind = struct.unpack('<HH', region(data, offset, 4))
        offset += 4
        if key in scalars or key in arrays:
            raise ValueError('Repeated metadata property')
        if kind in SCALAR_TYPES:
            width = SCALAR_TYPES[kind]
            scalars[key] = (width, int.from_bytes(region(data, offset, width), 'little'))
            offset += width
        elif kind in ARRAY_TYPES:
            size = u16(data, offset) * ARRAY_TYPES[kind]
            offset += 2
            arrays[key] = region(data, offset, size)
            offset += size
        elif kind == META_STRING_ARRAY:
            count = u16(data, offset)
            offset += 2
            items = []
            for _ in range(count):
                end = data.find(b'\0', offset)
                if end < 0:
                    raise ValueError('Unterminated metadata string')
                items.append(data[offset:end])
                offset = end + 1
            arrays[key] = items
        else:
            raise ValueError('Unsupported metadata type before required lane fields')
    schema = bytearray(geometry_schema(scalars))
    for key, at in EXTENSION_FIELDS.items():
        width, value = scalars[key]
        if width != 1:
            raise ValueError('Unexpected extension-size property width')
        schema[at] = value
    return scalars, bytes(schema), offset


def native_schema(elf, properties, schema):
    m = GeometryMachine(elf)
    m.words(ROOT, 0, ROOT + 8)
    m.mocks[GET_GEOMETRY_CONFIG] = lambda: m.ret(SCHEMA)
    m.execute(0x27AC5C, SCHEMA)
    for key in (*GEOMETRY_FIELDS, *EXTENSION_FIELDS):
        width, value = properties[key]
        m.execute({1: META_BYTE_SETTER, 2: META_HALF_SETTER}[width], ROOT, key, value)
    actual = bytes(m.u.mem_read(SCHEMA, 0x1A))
    if actual != schema[:0x1A]:
        raise ValueError('Native extension schema differs from metadata adapter')
    return len(GEOMETRY_FIELDS) + len(EXTENSION_FIELDS)


def reserve(m, raw):
    m.u.reg_write(m.regs[0], len(raw))
    m.allocate()
    address = m.u.reg_read(m.regs[0])
    m.u.mem_write(address, raw)
    return address


def config(m, schema, stride):
    m.words(CONFIG, HEADER_CONFIG, SCHEMA)
    m.words(HEADER_CONFIG + 8, stride)
    m.u.mem_write(SCHEMA, schema)


def number_override(raw):
    if len(raw) != EXT_LANE_NUMBERS_BYTES or raw[0] & EXT_KIND_MASK != EXT_LANE_NUMBERS:
        raise ValueError('Wrong lane-number override')
    return [None if value == LANE_UNKNOWN else value for value in raw[1:]]


def base_number(raw):
    value = raw & LANE_MASK
    return None if value == LANE_MASK else value


def connectivity(raw, schema):
    """Connection words and numeric fields, without assigning lane/route roles."""
    if len(raw) < CONNECTION_HEADER_BYTES or raw[0] & EXT_KIND_MASK != EXT_CONNECTIVITY:
        raise ValueError('Truncated or wrong connection record')
    if u16(raw, CONNECTION_SIZE_OFFSET) != len(raw):
        raise ValueError('Connection record length mismatch')
    # Native 2e749c..2e74c0 and 2e7648..2e76ec use this cumulative
    # reference table and the following two-byte row table.
    start = u16(schema, 6)
    row_bytes = schema[8]
    if start != CONNECTION_HEADER_BYTES or row_bytes != CONNECTION_ROW_BYTES:
        raise ValueError('Unreviewed connection schema')
    cumulative = list(region(raw, start, raw[CONNECTION_RANGES_OFFSET]))
    if cumulative != sorted(cumulative):
        raise ValueError('Unordered connection reference ranges')
    count = cumulative[-1] if cumulative else 0
    references_at = start + len(cumulative)
    rows_at = references_at + count * CONNECTION_REFERENCE_BYTES
    references = [u32(raw, references_at + i * CONNECTION_REFERENCE_BYTES) for i in range(count)]
    if rows_at + raw[CONNECTION_ROW_COUNT_OFFSET] * row_bytes != len(raw):
        raise ValueError('Connection row table does not exhaust record')
    rows = []
    for i in range(raw[CONNECTION_ROW_COUNT_OFFSET]):
        flags, fields = region(raw, rows_at + i * row_bytes, row_bytes)
        selector = flags >> CONNECTION_NIBBLE_SHIFT
        explicit = bool(flags & CONNECTION_FLAG_EXPLICIT)
        refs = []
        if explicit:
            if selector >= len(cumulative):
                raise ValueError('Connection reference selector outside table')
            first = cumulative[selector - 1] if selector else 0
            refs = references[first:cumulative[selector]]
        rows.append(dict(field_20=fields & CONNECTION_NIBBLE_MASK,
                         field_24=(fields >> CONNECTION_NIBBLE_SHIFT)
                         if flags & CONNECTION_FLAG_SECONDARY else 0,
                         bytes_28_2c=[fields >> CONNECTION_NIBBLE_SHIFT,
                                      int(not flags & CONNECTION_FLAG_INVERT_A), int(explicit),
                                      int(not flags & CONNECTION_FLAG_SECONDARY),
                                      int(bool(flags & CONNECTION_FLAG_D))],
                         reference_words=refs,
                         implicit_selector=None if explicit else selector))
    return dict(word_00=raw[CONNECTION_ROW_COUNT_OFFSET], halfwords_04_06=[u16(raw, CONNECTION_MASKS_OFFSET), u16(raw, CONNECTION_MASKS_OFFSET + 2)], rows=rows)


def unsigned_divide(m):
    numerator, denominator = m.args()[:2]
    if not denominator:
        raise ValueError('Unexpected zero native divisor')
    m.u.reg_write(m.regs[1], numerator % denominator)
    m.ret(numerator // denominator)


def native_connectivity(elf, raw, schema, reference_context=None):
    """Isolated stock type-3 branch with an explicit block-cache receiver.

    This is not execution of the complete routing request or availability gate.
    The gate is explicitly enabled in emulated memory to exercise this branch.
    Optional reference_context supplies actual node blocks, not decoded targets.
    """
    from unicorn.arm_const import UC_ARM_REG_R4, UC_ARM_REG_R6, UC_ARM_REG_R9
    m = GeometryMachine(elf)
    m.u.mem_write(INPUT, raw)
    config(m, schema, 9)
    m.words(OUTPUT + 4 + 0x138, OUTPUT + 0x400)
    m.words(STACK + 0x3C, NATIVE_PIC_BASE)
    m.words(STACK + 0x6C, elf.word(NATIVE_MODULE_LITERAL))
    m.words(STACK + 0x94, 0)
    if reference_context is not None:
        m.u.mem_write(HEADER_CONFIG, bytes(reference_context['header_config']))
        m.words(OUTPUT + 4 + 0x124, *reference_context['node_ids'])
        m.words(ROOT + 0x3C, CONFIG)
        m.words(STACK + 0x68, ROOT)
        m.words(STACK + 0xCC, OBJECT)
    gate = elf.word(NATIVE_PIC_BASE + elf.word(NATIVE_LANE_GATE_LOAD))
    m.u.mem_write(gate, b'\1')
    for register, value in ((UC_ARM_REG_R4, INPUT), (UC_ARM_REG_R6, CONFIG),
                            (UC_ARM_REG_R9, OUTPUT + 4)):
        m.u.reg_write(register, value)
    missing = []

    def no_implicit_cache():
        if reference_context is None:
            missing.append(1)
            m.ret(0)
        else:
            cluster_id = m.read_words(m.args()[2], 1)[0]
            m.ret(reserve(m, reference_context['attributes'](cluster_id)))

    m.mocks.update({0x6FDAC: lambda: m.ret(), 0x705A4: lambda: m.ret(),
                    0x70340: lambda: unsigned_divide(m),
                    0x2DDD1C: no_implicit_cache, 0x2D9120: lambda: m.ret(),
                    CONNECTION_END: lambda: m.u.reg_write(m.pc, STOP)})
    if reference_context is not None:
        # Skip only SDK diagnostic string construction/formatting after the
        # original node lookup and edge-reference decode. R8 keeps its native
        # result; native append and resolved-flag assignment still execute.
        m.mocks[0x2E7E4C] = lambda: m.u.reg_write(m.pc, 0x2E7FAC)
        m.mocks[0x6FE60] = lambda: m.ret()
    m.execute(CONNECTION_BEGIN)
    result = m.read_words(OUTPUT + 0x400, 1)[0]
    if not result:
        raise ValueError('Native connection branch produced no object')
    count, packed, table = m.read_words(result, 3)
    if count > MAX_NATIVE_ROWS:
        raise ValueError('Native connection count exceeds audit bound')
    rows = []
    for i in range(count):
        m.execute(CONNECTION_LOOKUP, table, i)
        row = m.read_words(m.u.reg_read(m.regs[0]), 1)[0]
        refs, n = m.read_words(row + 0xC, 2)
        if n > MAX_NATIVE_ROWS:
            raise ValueError('Native reference count exceeds audit bound')
        a, b = m.read_words(row + 0x20, 2)
        rows.append(dict(field_20=a, field_24=b, bytes_28_2c=list(m.u.mem_read(row + 0x28, 5)),
                         reference_words=list(m.read_words(refs, n))))
    return dict(word_00=count, halfwords_04_06=[packed & 0xFFFF, packed >> 16],
                rows=rows, missing_implicit_cache=len(missing))


def native_base_counts(elf, attributes, geometry, schema, stride, index):
    m = GeometryMachine(elf)
    a, g = reserve(m, attributes), reserve(m, geometry)
    config(m, schema, stride)
    m.execute(ATTRIBUTE_CONSTRUCTOR, OUTPUT)
    m.words(INPUT + 0x34, g, a, CONFIG)
    m.words(INPUT + 0xB8, index)
    m.u.mem_write(INPUT + 0xC0, b'\xff')  # All subedges, not one selected iterator.
    m.words(INPUT + 0xC4, OUTPUT + 4)
    reached = []

    def stop():
        reached.append(1)
        m.u.reg_write(m.pc, STOP)

    m.mocks.update({0x6FDAC: lambda: m.ret(), COUNTS_READY: stop})
    m.execute(ATTRIBUTE_READER, OBJECT, INPUT)
    if len(reached) != 1:
        raise ValueError('Native reader did not reach the base-count boundary')
    result = []
    for at in (0xE0, 0xFC):
        p, n = m.read_words(OUTPUT + at, 2)
        if n > MAX_NATIVE_ROWS:
            raise ValueError('Native base count vector exceeds audit bound')
        result.append(list(m.u.mem_read(p, n)))
    return result



def native_number_override(elf, raw, index, initial):
    """Stock type-13 assignment into the existing two directional vectors."""
    from unicorn.arm_const import UC_ARM_REG_R4, UC_ARM_REG_R9
    if len(raw) != EXT_LANE_NUMBERS_BYTES or raw[0] & EXT_KIND_MASK != EXT_LANE_NUMBERS:
        raise ValueError('Wrong lane-number override')
    if len(initial) != 2 or not initial[0] or len(initial[0]) != len(initial[1]):
        raise ValueError('Invalid initial number vectors')
    if not 0 <= index < len(initial[0]):
        raise ValueError('Override index outside initial vectors')
    m = GeometryMachine(elf)
    m.execute(ATTRIBUTE_CONSTRUCTOR, OUTPUT)
    for vector, data in zip((OUTPUT + 4 + 0xD4, OUTPUT + 4 + 0xF0), initial):
        m.execute(0x2DA598, vector, len(data))
        address = m.read_words(vector + 8, 1)[0]
        m.u.mem_write(address, bytes(data))
    m.u.mem_write(INPUT, raw)
    m.words(STACK + 0x1C, index)
    m.words(STACK + 0x88, OUTPUT + 4 + 0xD4)
    m.u.reg_write(UC_ARM_REG_R4, INPUT)
    m.u.reg_write(UC_ARM_REG_R9, OUTPUT + 4)
    m.mocks[CONNECTION_END] = lambda: m.u.reg_write(m.pc, STOP)
    m.execute(0x2E3684)
    result = []
    for at in (0xE0, 0xFC):
        address, n = m.read_words(OUTPUT + at, 2)
        result.append(list(m.u.mem_read(address, n)))
    return result


def extension_records(m, geometry, schema, sub, base):
    if not geometry[sub + SUB_LANE_NUMBER_OFFSET] & SUB_EXTENSION_PRESENT:
        return []
    wide = bool(geometry[CLUSTER_FLAGS_OFFSET] & WIDE_COORDINATES)
    at = sub + schema[9] + geometry[sub + 2] * schema[10]
    at += 0 if geometry[sub] & SUB_START_NODE else (8 if wide else 4)
    at += 0 if geometry[sub] & SUB_END_NODE else (8 if wide else 4)
    # The final subedge stores no next-record length prefix. Native 2d7a2c
    # and 14e2c3c distinguish this bit from extension presence in byte 1.
    at += 0 if geometry[sub] & SUB_FINAL else 2
    result = []
    for _ in range(MAX_EXTENSIONS):
        tag = region(geometry, at, 1)[0]
        m.execute(SIZE_FUNCTION, base + at, CONFIG)
        size = m.u.reg_read(m.regs[0])
        if not size:
            raise ValueError('Unsupported zero-size extension')
        raw = region(geometry, at, size)
        result.append((at, tag & EXT_KIND_MASK, raw))
        if not tag & EXT_MORE:
            return result
        at += size
    raise ValueError('Extension chain exceeds audit bound')


def audit(library, basic_path, report):
    elf = SavedELF(library, PATHFINDER_SHA256)
    basic = basic_path.read_bytes()
    if digest(basic) != LANE_BASIC_SHA256:
        raise ValueError('Changed Baltic Basic input')
    manifest = json.loads((basic_path.parent / 'content.pkg').read_text())
    item = next(x for x in manifest['file'] if x['name'] == basic_path.name)
    check = item['checksum']
    if (item['filesize'] != len(basic) or
            region(basic, check['offset'], check['size']).hex() != check['value'] or
            manifest['PSF_Detailed_Version'] != '60DREID4ADAS7'):
        raise ValueError('Saved map manifest differs')
    properties, schema, metadata_bytes = metadata(header(basic))
    assignments = native_schema(elf, properties, schema)
    stride = properties[HEADER_STRIDE_KEY][1]
    kinds, numbers = Counter(), Counter()
    edges_checked = subedges_checked = connections_checked = overrides_checked = 0
    implicit = 0
    leaves, examples, series = [], [], []
    for group in road_indices(basic):
        for entry in group['entries'][:SAMPLE_LEAVES_PER_GROUP]:
            attributes = decompress(basic, *entry['attributes'])
            geometry = decompress(basic, *entry['geometry'])
            m = GeometryMachine(elf)
            base = reserve(m, geometry)
            config(m, schema, stride)
            for index in range(geometry[EDGE_COUNT_OFFSET]):
                records = subrecords(geometry, schema, index)
                expected = [LANE_UNKNOWN if base_number(geometry[p + SUB_LANE_NUMBER_OFFSET]) is None
                            else base_number(geometry[p + SUB_LANE_NUMBER_OFFSET]) for p in records]
                native = native_base_counts(elf, attributes, geometry, schema, stride, index)
                # Native all-subedge loading substitutes zero only when the
                # first subedge has encoded 7; later 7 entries become 255.
                a, b = list(expected), list(expected)
                if a[0] == LANE_UNKNOWN:
                    a[0], b[0] = 0, 0
                if native != [a, b]:
                    raise ValueError('Native base-number vectors differ: %s edge %s: %s != %s' % (entry['cluster_id'], index, native, [a, b]))
                edges_checked += 1
                effective = []
                for subindex, sub in enumerate(records):
                    subedges_checked += 1
                    number = base_number(geometry[sub + SUB_LANE_NUMBER_OFFSET])
                    numbers[str(number)] += 1
                    directional = [number, number]
                    for at, kind, raw in extension_records(m, geometry, schema, sub, base):
                        kinds[str(kind)] += 1
                        if kind == EXT_CONNECTIVITY:
                            host = connectivity(raw, schema)
                            actual = native_connectivity(elf, raw, schema)
                            compared = dict(host)
                            compared['rows'] = [{k: v for k, v in row.items() if k != 'implicit_selector'}
                                                for row in host['rows']]
                            missing = actual.pop('missing_implicit_cache')
                            if actual != compared:
                                raise ValueError('Native connection object differs from raw decoder')
                            connections_checked += 1
                            implicit += missing
                        elif kind == EXT_LANE_NUMBERS:
                            if len(raw) != EXT_LANE_NUMBERS_BYTES:
                                raise ValueError('Unreviewed directional lane-number size')
                            initial = [[1, LANE_UNKNOWN, 3], [3, LANE_UNKNOWN, 1]]
                            native = native_number_override(elf, raw, 1, initial)
                            if native != [[1, raw[1], 3], [3, raw[2], 1]]:
                                raise ValueError('Native directional override differs')
                            directional = number_override(raw)
                            overrides_checked += 1
                        else:
                            continue
                        if len(examples) < 12 or (kind == EXT_LANE_NUMBERS and
                                                 not any(x['kind'] == kind for x in examples)):
                            examples.append(dict(cluster_id=entry['cluster_id'], edge_index=index,
                                                 subedge_index=subindex, offset=at, kind=kind,
                                                 raw_hex=raw.hex()))
                    effective.append(directional)
                series.append(dict(edge_id=(entry['cluster_id'] << 8) | index,
                                   subedge_numbers=effective))
            leaves.append(entry['cluster_id'])
            print('Lane source audit:', len(leaves), 'leaves,', edges_checked, 'edges,',
                  connections_checked, 'connection records', flush=True)
    result = dict(pathfinder_sha256=elf.sha256, basic_sha256=LANE_BASIC_SHA256,
                  metadata_prefix_bytes=metadata_bytes, native_schema_assignments=assignments,
                  sample_leaves_per_group=SAMPLE_LEAVES_PER_GROUP, cluster_ids=leaves,
                  edges_checked=edges_checked, subedges_checked=subedges_checked,
                  base_number_histogram=dict(numbers), extension_histogram=dict(kinds),
                  native_connection_records_equal=connections_checked,
                  lane_number_override_records=overrides_checked,
                  unresolved_implicit_cache_requests=implicit, examples=examples,
                  directional_number_series=series,
                  scope='Pinned Basic sample; native base-count prefix and isolated type-3 branch. Gate enabled only in emulated memory. Implicit reference cache absent. No full routing engine, role binding, live scene/HUD provider or HU.')
    report.write_text(json.dumps(result, indent=2) + '\n')
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('library', 'basic', 'report'):
        parser.add_argument(name, type=Path)
    args = parser.parse_args()
    result = audit(args.library, args.basic, args.report)
    print('PSF lane source:', result['edges_checked'], 'edges and',
          result['native_connection_records_equal'], 'native connection records matched')


if __name__ == '__main__':
    main()
