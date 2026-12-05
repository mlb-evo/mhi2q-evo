#!/usr/bin/env python3
"""Audit saved OEM ExitView identifiers through the actual model/preparer ARM.

The native parser, validation/sorting and prepared-row/width rules execute.
SDString/SDChar/tokenizer imports are explicit host lexical receivers, not the
SDK implementation. The saved HUD dictionary is a pattern corpus, never a
geographic map or route. No PSF lookup, nav process, graphics or HU connection.
"""
import argparse
from collections import Counter
import gzip
import hashlib
import json
from pathlib import Path
import struct
import sys
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.emulate_p5092_kdk_input import PATHFINDER_SHA256, INPUT, OBJECT
from tools.firmware.emulate_p5092_exit_axis import machine

HUD_SHA256 = 'ee6aaf0b3e96703a780ae07aa0c3bb454945240500e511db7ca6cc57e6807718'
INITIALIZE_IDENTIFIER = 0x136AAC8
MODEL_OFFSET = 8
DESCRIPTOR_OFFSET = 0x18
LANE_VECTOR = 0x1C
PREPARED_VECTOR = 0x50
DIRECTION_VECTOR, EXTRA_VECTOR = 8, 0x28
PREPARED_EXTRA_VECTOR, PREPARED_LEG_STRIDE = 0x5C, 0x18
EVENT_VECTOR, EVENT_LEG_STRIDE, EVENT_BYTES = 0x80, 0x0C, 20
LANE_BYTES, PREPARED_BYTES = 20, 32
MAX_RECORDS, MAX_LEGS = 64, 4
STRING_INPUT, ARRAY_STRINGS = INPUT + 0x5000, INPUT + 0x6000
# Import names were bound through the pinned ELF .rel.plt/.dynsym tables.
STRING_CTOR, STRING_COPY, STRING_ASSIGN_C = 0x6FADC, 0x6F6F8, 0x70814
STRING_EMPTY, STRING_LENGTH, STRING_MID = 0x6FD94, 0x6FEF0, 0x6F1D0
PARSE_INT, PARSE_USHORT, PARSE_SHORT = 0x6F4DC, 0x6F4F4, 0x6F320
STRING_DTOR, STRING_COPY_CTOR = 0x6FE60, 0x6F038
CHAR_CTOR, CHAR_COPY, CHAR_DTOR = 0x6FB0C, 0x6F4E8, 0x6FB60
ARRAY_CTOR, STRING_SPLIT = 0x6FB9C, 0x6F95C
ARRAY_AT, ARRAY_COUNT, ARRAY_DTOR = 0x6FBE4, 0x6FDF4, 0x6FDDC
TOKEN_CTOR, TOKENIZE, TOKEN_AT, TOKEN_DTOR = 0x6ED74, 0x6F908, 0x6F1AC, 0x70610
TOKEN_DELIMITER, TOKEN_COUNT = 4, 0x24
SDK_STRING_SLOT_BYTES = 32
SDK_HEX_RADIX = 16
NATIVE_SUCCESS = 1


def corpus(path):
    raw = path.read_bytes()
    if hashlib.sha256(raw).hexdigest() != HUD_SHA256:
        raise ValueError('Changed saved HUD identifier dictionary')
    rows = []
    identifiers, ids = set(), set()
    for line in gzip.decompress(raw).decode('ascii').splitlines():
        identifier, number = line.split(';')
        if not identifier or identifier in identifiers or not number.isdigit():
            raise ValueError('Malformed or repeated HUD dictionary entry')
        number = int(number)
        if number in ids:
            raise ValueError('Repeated HUD number')
        identifiers.add(identifier)
        ids.add(number)
        rows.append((identifier, number))
    return rows


def _vector(m, address, size, unpack):
    begin, end = m.read_words(address, 2)
    if end < begin or (end - begin) % size or end - begin > MAX_RECORDS * size:
        raise ValueError('Malformed native vector')
    return [list(unpack(bytes(m.u.mem_read(at, size)))) for at in range(begin, end, size)]


def _signed(value):
    return value - (1 << 32) if value & (1 << 31) else value


def _record(raw):
    from_lane, direction, to_lane, forced, recommended, kind = struct.unpack('<III BB 2x I', raw)
    return [from_lane, direction, to_lane, forced, recommended, kind]


def _row(raw):
    _, first, last, entrance, outgoing, entrance_width, outgoing_width, opening, closing = \
        struct.unpack('<Iii ff II BB 2x', raw)
    return [first, last, entrance, outgoing, entrance_width, outgoing_width, opening, closing]


def _event(raw):
    return list(struct.unpack('<f iiii', raw))


def full_state(m):
    """Complete decoded model and prepared output, for port differential tests."""
    model = OBJECT + MODEL_OFFSET
    legs, descriptor, seen = [], model + DESCRIPTOR_OFFSET, set()
    while descriptor:
        if descriptor in seen or len(legs) == MAX_LEGS:
            raise ValueError('Malformed/cyclic model output')
        seen.add(descriptor)
        _, recommended, route = m.read_words(descriptor + 16, 3)
        legs.append(dict(
            header=m.u.mem_read(descriptor + 4, 1)[0],
            directions=[d[0] for d in _vector(m, descriptor + DIRECTION_VECTOR, 4, lambda r: struct.unpack('<I', r))],
            recommended=_signed(recommended), route=_signed(route),
            records=_vector(m, descriptor + LANE_VECTOR, LANE_BYTES, _record),
            extras=_vector(m, descriptor + EXTRA_VECTOR, LANE_BYTES, _record)))
        descriptor = m.read_words(descriptor, 1)[0]
    prepared = []
    for leg in range(2):
        prepared.append(dict(
            rows=_vector(m, model + PREPARED_VECTOR + leg * PREPARED_LEG_STRIDE, PREPARED_BYTES, _row),
            extras=_vector(m, model + PREPARED_EXTRA_VECTOR + leg * PREPARED_LEG_STRIDE, PREPARED_BYTES, _row),
            events=_vector(m, model + EVENT_VECTOR + leg * EVENT_LEG_STRIDE, EVENT_BYTES, _event)))
    return dict(legs=legs, prepared=prepared)


def run(elf, identifier, full=False, after=None):
    """after(m), when given, runs on the decoded model before its state is read."""
    if not identifier or len(identifier) > 1024 or any(c not in '0123456789abcdefABCDEF-+' for c in identifier):
        raise ValueError('Unsupported audit input')
    m = machine(elf)
    strings, arrays, tokens = {STRING_INPUT: identifier}, {}, {}

    def ctor():
        address = m.args()[0]
        strings[address] = ''
        m.ret(address)

    def assign():
        target, source = m.args()[:2]
        strings[target] = strings[source]
        m.ret(target)

    def assign_c():
        target, source = m.args()[:2]
        strings[target] = elf.string(source)
        m.ret(target)

    def mid():
        target, source, start, count = m.args()
        strings[target] = strings[source][start:start + count]
        m.ret(target)

    def parse():
        source, valid, radix = m.args()[:3]
        if radix != SDK_HEX_RADIX:
            raise ValueError('Unexpected SDK number radix')
        text = strings[source]
        ok = bool(text) and all(c in '0123456789abcdefABCDEF' for c in text)
        m.u.mem_write(valid, bytes([ok]))
        m.ret(int(text, radix) if ok else 0)

    def char():
        target, value = m.args()[:2]
        m.u.mem_write(target, bytes([value & 255]))
        m.ret(target)

    def char_copy():
        target, source = m.args()[:2]
        m.u.mem_write(target, bytes(m.u.mem_read(source, 1)))
        m.ret(target)

    def array_init():
        arrays[m.args()[0]] = []
        m.ret()

    def split():
        source, delimiter, target, _ = m.args()
        arrays[target] = strings[source].split(chr(m.u.mem_read(delimiter, 1)[0]))
        m.ret(len(arrays[target]))

    def array_at():
        array, index = m.args()[:2]
        target = ARRAY_STRINGS + index * SDK_STRING_SLOT_BYTES
        strings[target] = arrays[array][index]
        m.ret(target)

    def token_init():
        target = m.args()[0]
        tokens[target] = []
        m.words(target + TOKEN_COUNT, 0)
        m.ret(target)

    def tokenize():
        target, source, _, _ = m.args()
        tokens[target] = strings[source].split(chr(m.u.mem_read(target + TOKEN_DELIMITER, 1)[0]))
        m.words(target + TOKEN_COUNT, len(tokens[target]))
        m.ret()

    def token_at():
        target, source, index = m.args()[:3]
        strings[target] = tokens[source][index]
        m.ret(target)

    m.mocks.update({
        STRING_CTOR: ctor, STRING_COPY: assign, STRING_ASSIGN_C: assign_c,
        STRING_EMPTY: lambda: m.ret(not strings[m.args()[0]]),
        STRING_LENGTH: lambda: m.ret(len(strings[m.args()[0]])), STRING_MID: mid,
        PARSE_INT: parse, PARSE_USHORT: parse, PARSE_SHORT: parse,
        STRING_DTOR: lambda: m.ret(), STRING_COPY_CTOR: assign,
        CHAR_CTOR: char, CHAR_COPY: char_copy, CHAR_DTOR: lambda: m.ret(),
        ARRAY_CTOR: array_init, STRING_SPLIT: split, ARRAY_AT: array_at,
        ARRAY_COUNT: lambda: m.ret(len(arrays[m.args()[0]])), ARRAY_DTOR: lambda: m.ret(),
        TOKEN_CTOR: token_init, TOKENIZE: tokenize, TOKEN_AT: token_at, TOKEN_DTOR: lambda: m.ret(),
    })
    m.sdk_strings = strings  # for after(): native code that builds SDK strings
    m.execute(INITIALIZE_IDENTIFIER, OBJECT + MODEL_OFFSET, STRING_INPUT)
    result = m.u.reg_read(m.regs[0])
    if after:
        result = after(m, result)
    if full:
        return dict(identifier=identifier, result=result, **full_state(m))
    legs, descriptor = [], OBJECT + MODEL_OFFSET + DESCRIPTOR_OFFSET
    seen = set()
    while descriptor:
        if descriptor in seen or len(legs) == MAX_LEGS:
            raise ValueError('Malformed/cyclic model output')
        seen.add(descriptor)
        begin, end, _ = m.read_words(descriptor + LANE_VECTOR, 3)
        if end < begin or (end - begin) % LANE_BYTES or end - begin > MAX_RECORDS * LANE_BYTES:
            raise ValueError('Malformed lane output vector')
        records = []
        for at in range(begin, end, LANE_BYTES):
            records.append(list(struct.unpack('<III BB 2x I', m.u.mem_read(at, LANE_BYTES))))
        legs.append(dict(header=m.u.mem_read(descriptor + 4, 1)[0], records=records))
        descriptor = m.read_words(descriptor, 1)[0]
    prepared_legs = []
    for vector in (PREPARED_VECTOR, PREPARED_VECTOR + 0x18):
        start, end, _ = m.read_words(OBJECT + MODEL_OFFSET + vector, 3)
        if end < start or (end - start) % PREPARED_BYTES or end - start > MAX_RECORDS * PREPARED_BYTES:
            raise ValueError('Malformed prepared output vector')
        prepared = []
        for at in range(start, end, PREPARED_BYTES):
            _, first, last, entrance, outgoing, start_rule, end_rule = struct.unpack_from(
                '<III ff II', m.u.mem_read(at, PREPARED_BYTES))
            prepared.append(dict(first=first, last=last, entrance=entrance, outgoing=outgoing,
                                 entrance_width=start_rule, outgoing_width=end_rule))
        prepared_legs.append(prepared)
    return dict(identifier=identifier, result=result, legs=legs, prepared=prepared_legs)


def source_evidence(elf):
    # Static direct-call edges, verified against this image rather than inferred
    # from string presence alone. The producers consume an existing route.
    edges = (
        (0x3FBC74, 0x3FAFB8, 'JunctionImage lane data'),
        (0x3FBCA8, 0xA27928, 'connection model construction'),
        (0x3FBD74, 0xA258D0, 'model identifier serialization'),
        (0x3FC698, 0x3FA040, 'image-info type 7 publication'),
        (0x3FCB60, 0x3FB670, 'two-maneuver identifier construction'),
        (0x3FCBC0, 0x3FA040, 'image-info type 8 publication'),
        (0x136AAF4, 0xA27BF0, 'identifier decoding'),
        (0x136AB40, 0x136A468, 'prepared lane rows'),
        (0x142F42C, 0x140DDA4, 'loaded road attributes lookup'),
        (0x142F458, 0x14202C0, 'cached subedge iterator lookup'),
    )
    if elf.word(0x3FC694) != 0xE3A00007 or elf.word(0x3FCBB4) != 0xE3A00008:
        raise ValueError('Changed native image-info publication types')
    result = []
    for site, target, role in edges:
        if elf.arm_bl_target(site) != target:
            raise ValueError('Changed native source call edge')
        result.append(dict(site=hex(site), target=hex(target), role=role))
    return result


def lane_number_probe(elf, attributes_present, iterator_present, at_end):
    """Execute LaneNumber with synthetic caches; no PSF attribute decoding."""
    m = machine(elf)
    context, container, attributes_cache = INPUT + 0x1000, INPUT + 0x1100, INPUT + 0x1200
    iterator_context, iterator_cache = INPUT + 0x1300, INPUT + 0x1400
    attribute_table, attribute_node = INPUT + 0x1500, INPUT + 0x1600
    iterator_table, iterator_node = INPUT + 0x1700, INPUT + 0x1800
    attributes, values, edge = INPUT + 0x2000, INPUT + 0x2300, INPUT + 0x2400
    native_edge = 0x22
    m.words(OBJECT + 0x2C, context)
    m.words(context + 0x50, container)
    m.words(context + 0x0C, iterator_context)
    m.words(container + 0x34, attributes_cache)
    m.words(iterator_context + 0x15C, iterator_cache)
    m.words(attributes_cache + 8, attribute_table, int(attributes_present))
    m.words(attribute_table, attribute_node)
    m.words(attribute_node, 0, 0, native_edge, attributes)
    m.words(iterator_cache + 8, iterator_table, int(iterator_present))
    m.words(iterator_table, iterator_node)
    m.words(iterator_node, 0, 0, native_edge, 0 if at_end else 1)
    m.words(attributes + 0x128, 0)
    m.words(attributes + 0xE0, values)
    m.words(attributes + 0xFC, values, 3)
    m.u.mem_write(values, bytes([2, 3, 4]))
    m.words(edge, native_edge)

    def unsigned_divide():
        numerator, denominator = m.args()[:2]
        if not denominator:
            raise ValueError('Unexpected zero cache bucket count')
        m.u.reg_write(m.regs[1], numerator % denominator)
        m.ret(numerator // denominator)

    m.mocks[0x70340] = unsigned_divide  # __aeabi_uidivmod, not a lane-data receiver
    m.execute(0x142F3E8, OBJECT, edge)
    return m.u.reg_read(m.regs[0])


def audit(library, hud):
    elf = SavedELF(library, PATHFINDER_SHA256)
    edges = source_evidence(elf)
    lane_numbers = dict(missing_attribute=lane_number_probe(elf, False, False, False),
                        missing_iterator=lane_number_probe(elf, True, False, False),
                        at_end=lane_number_probe(elf, True, True, True),
                        inside=lane_number_probe(elf, True, True, False))
    inputs = corpus(hud)
    rows = []
    for index, (identifier, number) in enumerate(inputs):
        row = run(elf, identifier)
        row['hud_number'] = number
        rows.append(row)
        if (index + 1) % 480 == 0:
            print('Native identifier corpus:', index + 1, '/', len(inputs), flush=True)
    return dict(library_sha256=PATHFINDER_SHA256, hud_sha256=HUD_SHA256,
                counts=dict(Counter(str(row['result']) for row in rows)), cases=rows,
                source_call_edges=edges, lane_number_accessor=lane_numbers,
                scope='Native parser/model/row preparation; SDK lexical imports and runtime receivers mocked. HUD patterns only, no geographic assignment, PSF query, GPU or HU.')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('library', 'hud', 'report'):
        parser.add_argument(name, type=Path)
    args = parser.parse_args()
    report = audit(args.library, args.hud)
    args.report.write_text(json.dumps(report, indent=2) + '\n')
    print('Native identifier results:', report['counts'])


if __name__ == '__main__':
    main()
