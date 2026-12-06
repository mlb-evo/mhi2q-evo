#!/usr/bin/env python3
"""Execute the saved ExitView lane-record builder (libPathfinderApp 0x3FAFB8).

The builder turns one junction's lane data into the 20-byte records that the
model (0x1366xxx) consumes. Its three native paths run unchanged in Unicorn:
explicit lane connections, the two-direction lane split and the special-lane
mask layout, followed by the record sort and left exit-lane fill (0xA24FB8).
Inputs are synthetic junctions; allocation, memory copies, ABI division and
the trace gate are explicit mocks. Local saved firmware only, no HU access.
"""
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.emulate_p5092_kdk_geometry import GeometryMachine, check_image  # noqa: F401
from tools.firmware.emulate_p5092_kdk_input import INPUT, OBJECT, PATHFINDER_SHA256  # noqa: F401

BUILD_RECORDS = 0x3FAFB8
UIDIV, UIDIVMOD = 0x6FC98, 0x70340
PINNED_WORDS = {BUILD_RECORDS: 0xE92D4FF0, 0x3F9528: 0xE92D0030, 0xA2ACC4: 0xE92D4FF0,
                0xA2AA60: 0xE92D45F0, 0xA24FB8: 0xE92D47F0}
# Native lane-data object read by 0x3FAFB8 (filled by 0x3F95BC).
CONNECTION_VECTOR, CONNECTION_COUNT = 0x08, 0x0C
ENTRANCE_LANES, DIRECTION_MASK, ROUTE_DIRECTION, BIAS = 0x1C, 0x1E, 0x20, 0x21
OUTGOING_LANES = 0x2C
SPECIAL_FLAGS = 0x40
ENTRANCE_MASK, EXIT_MASK = 0x44, 0x4C
CONNECTION_BYTES = 12
CONNECTION_TYPE, CONNECTION_FORCED, CONNECTION_FROM, CONNECTION_DIRECTION, CONNECTION_TO = 4, 5, 6, 7, 8
RECORD_BYTES = 20
DIRECTION_SLOTS = 16
MAX_CONNECTIONS = 32
JUNCTION = INPUT
POINTERS = INPUT + 0x100
CONNECTIONS = INPUT + 0x200
LANE_COUNTS = INPUT + 0x600
VECTOR = OBJECT


def check(elf):
    for address, expected in PINNED_WORDS.items():
        if elf.word(address) != expected:
            raise ValueError('Changed record builder instruction at %#x' % address)


def _divide(m, remainder):
    a, b = m.args()[:2]
    if not b:
        raise ValueError('ABI divide by zero')
    if remainder:
        m.u.reg_write(m.regs[1], a % b)
    m.ret(a // b)


def place(m, junction):
    """Writes a junction lane-data object at JUNCTION (layout of 0x3F95BC)."""
    connections = junction['connections']
    if len(connections) > MAX_CONNECTIONS or len(junction['outgoing']) != DIRECTION_SLOTS:
        raise ValueError('Unsupported junction input')
    m.mocks.update({UIDIV: lambda: _divide(m, False), UIDIVMOD: lambda: _divide(m, True)})
    for index, (kind, forced, source, direction, target) in enumerate(connections):
        element = CONNECTIONS + index * CONNECTION_BYTES
        m.u.mem_write(element + CONNECTION_TYPE, bytes([kind, forced, source, direction, target]))
        m.words(POINTERS + index * 4, element)
    m.u.mem_write(LANE_COUNTS, bytes(junction['outgoing']))
    m.words(JUNCTION + CONNECTION_VECTOR, POINTERS, len(connections))
    m.u.mem_write(JUNCTION + ENTRANCE_LANES, bytes([junction['entrance']]))
    m.u.mem_write(JUNCTION + DIRECTION_MASK, struct.pack('<H', junction['directions']))
    m.u.mem_write(JUNCTION + ROUTE_DIRECTION, struct.pack('<bB', junction['route'], junction['bias']))
    m.words(JUNCTION + OUTGOING_LANES, LANE_COUNTS)
    m.u.mem_write(JUNCTION + SPECIAL_FLAGS, bytes(junction['special']))
    for offset, (count, mask) in ((ENTRANCE_MASK, junction['entrance_mask']),
                                  (EXIT_MASK, junction['exit_mask'])):
        m.words(JUNCTION + offset, mask)
        m.u.mem_write(JUNCTION + offset + 4, bytes([count]))
    return JUNCTION


def run(elf, junction):
    """junction: dict with connections [[type, forced, from, direction, to]],
    entrance, directions (mask), route (signed), bias, outgoing (16 counts),
    special [two flags], entrance_mask/exit_mask [count, mask], override."""
    m = GeometryMachine(elf)
    place(m, junction)
    m.words(VECTOR, 0, 0, 0)
    m.execute(BUILD_RECORDS, VECTOR, JUNCTION, junction['override'])
    result = m.u.reg_read(m.regs[0])
    records = []
    data = m.vector(0, RECORD_BYTES)
    for at in range(0, len(data), RECORD_BYTES):
        source, direction, target, forced, recommended, kind = struct.unpack_from('<III BB 2x I', data, at)
        records.append([source, direction, target, forced, recommended, kind])
    return dict(result=result, records=records)
