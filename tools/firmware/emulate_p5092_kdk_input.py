#!/usr/bin/env python3
"""Check selected saved KDK/PSF adapter ARM with synthetic inputs using Unicorn.

No HU access or firmware execution outside the emulator. Spatial lookup, edge
loading, trace enablement and delete are explicit mocks. This does not parse a
real PSF, build a complete intersection or render a frame.
"""

import argparse
import json
from pathlib import Path
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.inspect_p5092_wireless_path import SavedELF


PATHFINDER_SHA256 = '357663e8a44787aa73ae917e4b48d399265a01601b7700efe55dacf62008d0e8'
FIRMWARE_MAP_BYTES = 0x1800000
MEMORY = 0x2000000
SYNTHETIC_MEMORY_BYTES = 0x20000
STACK = MEMORY + 0x1e000
STOP = MEMORY + 0x1f000
OBJECT = MEMORY + 0x1000
INPUT = MEMORY + 0x2000
OUTPUT = MEMORY + 0x3000
RECORDS = MEMORY + 0x4000
BUFFER = MEMORY + 0x5000
EDGE = MEMORY + 0x6000
GEOMETRY = MEMORY + 0x7000
POINTS = MEMORY + 0x8000

# Addresses and offsets are local ABI facts for the hash-pinned library above,
# not a published PSF format or an interface suitable for installation.
KDK_CHECK_LOAD = 0xab8214
KDK_AREA_WRAPPER = 0xad9cf4
PSF_AREA_ADAPTER = 0x99cd98
PSF_SUPPORT_GATE = 0x152acf0
PSF_SPATIAL_QUERY = 0x1535380
KDK_EDGE_ADAPTER = 0xad9b30
BASE_EDGE_LOADER = 0x2a5f4c
TRACE_ACTIVE = 0x70658
DELETE = 0x6f248
AREA_RECORD_BYTES = 20
POINT_BYTES = 8
ADAPTER_INFO_BYTES = 18
EDGE_ID_TAG_MASK = 0x08000000
WORD_MASK = 0xffffffff
INSTRUCTION_LIMIT = 20000

# Independently reviewed ARM words; fail before emulation if these change.
WORDS = {
    0xab8220: 0xe5900038, 0xab8224: 0xe2851014,
    0xab8244: 0xe9920028, 0xab8270: 0xe8bd80f0,
    0xad9cf8: 0xe5900000, 0xad9d10: 0xe2822004,
    0x2a36dc: 0xe5933018, 0x2a3718: 0xe5933018,
    0x2a816c: 0xe5802000, 0x2a8020: 0xe5950004,
    0x99ce1c: 0xe3a0c005, 0x99cf00: 0xe3c88302,
    0x99cf30: 0xe2833014, 0xad9b60: 0xe3c33302,
    0xad9b7c: 0xe59310f4, 0xad9b80: 0xe59320f0,
    0xad9c28: 0xe5954014, 0xad9c2c: 0xe5953010,
    0xad9c34: 0xe1a041c4, 0xad9c7c: 0xe5820004,
    0xad9c80: 0xe7831187,
}
BRANCHES = {
    0xab822c: 0xad9cf4, 0x2a3540: 0x2a814c,
    0x2a8024: 0x99cd98, 0x99cdcc: 0x152acf0,
    0x99ce24: 0x1535380, 0x15353cc: 0x152b8b4,
    0x15354ec: 0x1535320, 0x153535c: 0x152bb10,
    0xad7428: 0xacd4a8, 0xacd4fc: 0xad9b30,
    0xad9b54: 0x2a5f4c, 0x2a5f94: 0x2a5ad0,
    0x2a81cc: 0x99d760, 0x99da94: 0x9aabf4,
    0x9aacf8: 0x99ef44, 0x9aad04: 0x9a2270,
    0xab8d04: 0xad93c8, 0xad9400: 0xad71e8,
    0xad940c: 0xad3270, 0xad32d8: 0xad1cb4,
    0xad9414: 0xacf10c,
}


class Machine:
    def __init__(self, elf):
        from unicorn import Uc, UC_ARCH_ARM, UC_MODE_ARM, UC_HOOK_CODE
        from unicorn.arm_const import (
            UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3,
            UC_ARM_REG_SP, UC_ARM_REG_LR, UC_ARM_REG_PC,
        )
        self.u = Uc(UC_ARCH_ARM, UC_MODE_ARM)
        self.regs = (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3)
        self.sp, self.lr, self.pc = UC_ARM_REG_SP, UC_ARM_REG_LR, UC_ARM_REG_PC
        self.u.mem_map(0, FIRMWARE_MAP_BYTES)
        self.u.mem_map(MEMORY, SYNTHETIC_MEMORY_BYTES)
        for va, offset, size in elf.segments:
            self.u.mem_write(va, elf.raw[offset:offset + size])
        self.mocks = {}
        self.mock_calls = []
        self.u.hook_add(UC_HOOK_CODE, self.hook)

    def words(self, address, *values):
        self.u.mem_write(address, struct.pack('<' + 'I' * len(values),
                                             *(v & WORD_MASK for v in values)))

    def read_words(self, address, count):
        return struct.unpack('<' + 'I' * count, self.u.mem_read(address, count * 4))

    def args(self):
        return tuple(self.u.reg_read(r) for r in self.regs)

    def ret(self, value=0):
        self.u.reg_write(self.regs[0], value)
        self.u.reg_write(self.pc, self.u.reg_read(self.lr))

    def hook(self, uc, address, size, unused):
        if address in self.mocks:
            self.mock_calls.append(address)
            self.mocks[address]()

    def run(self, address, *args):
        self.u.reg_write(self.sp, STACK)
        self.u.reg_write(self.lr, STOP)
        for reg, value in zip(self.regs, args):
            self.u.reg_write(reg, value)
        self.u.emu_start(address, STOP, count=INSTRUCTION_LIMIT)
        if self.u.reg_read(self.pc) != STOP:
            raise ValueError('Emulation did not return normally')
        return self.u.reg_read(self.regs[0])


def check_area(elf, supported=True, query_success=True, records=()):
    m = Machine(elf)
    m.words(OBJECT, INPUT)
    m.words(INPUT, INPUT)
    m.words(INPUT + 0x100, 101, 202, 303, 404)
    m.words(OUTPUT, BUFFER, BUFFER, BUFFER + AREA_RECORD_BYTES * 4)
    m.mocks[PSF_SUPPORT_GATE] = lambda: m.ret(int(supported))
    m.mocks[DELETE] = lambda: m.ret()

    def spatial_query():
        _, rectangle, vector, query_argument = m.args()
        assert m.read_words(rectangle, 4) == (101, 404, 303, 202)
        assert query_argument == 0 and m.read_words(m.u.reg_read(m.sp), 1) == (5,)
        for index, record in enumerate(records):
            m.words(RECORDS + index * AREA_RECORD_BYTES, *record)
        end = RECORDS + len(records) * AREA_RECORD_BYTES
        m.words(vector, RECORDS, end, end)
        m.ret(int(query_success))

    m.mocks[PSF_SPATIAL_QUERY] = spatial_query
    result = m.run(PSF_AREA_ADAPTER, OBJECT, INPUT + 0x100, OUTPUT)
    assert result == int(supported and query_success)
    start, end, _ = m.read_words(OUTPUT, 3)
    actual = [m.read_words(at, 5) for at in range(start, end, AREA_RECORD_BYTES)]
    # Literal expectations are supplied by the caller, not decoded by a second
    # copy of the implementation. The unknown query argument 5 is not named LOD.
    return actual, m.mock_calls


def check_load_gate(elf, loader_result, count):
    m = Machine(elf)
    m.words(OBJECT + 0x38, INPUT)
    m.words(INPUT + 4, BUFFER, BUFFER + count * AREA_RECORD_BYTES)

    def loader():
        wrapper, rectangle, _, _ = m.args()
        assert wrapper == INPUT and rectangle == OBJECT + 0x14
        m.ret(int(loader_result))

    m.mocks[KDK_AREA_WRAPPER] = loader
    m.mocks[TRACE_ACTIVE] = lambda: m.ret()
    result = m.run(KDK_CHECK_LOAD, OBJECT)
    assert result == int(loader_result and count > 0)
    return result


def check_edge(elf, state, points):
    m = Machine(elf)
    m.words(INPUT, 0x08123456)
    m.words(EDGE, 1, 2)
    m.words(EDGE + 0x10, POINTS, POINTS + len(points) * POINT_BYTES)
    m.words(EDGE + 0x38, 1)
    m.u.mem_write(EDGE + 0x3c, bytes([0x0e, 0x90]))
    m.words(EDGE + 0x54, state)
    m.words(EDGE + 0xf0, POINTS, POINTS + (4 if points else 0))
    m.words(EDGE + 0x20c, 1)
    for index, point in enumerate(points):
        m.words(POINTS + index * POINT_BYTES, *point)
    m.words(GEOMETRY + 8, BUFFER, len(points), len(points))

    def edge_loader():
        result, _, requested_id, _ = m.args()
        assert requested_id == INPUT
        m.words(result, EDGE, 0)  # No synthetic shared_ptr owner to destroy.
        m.ret(result)

    m.mocks[BASE_EDGE_LOADER] = edge_loader
    m.run(KDK_EDGE_ADAPTER, OBJECT, OUTPUT, GEOMETRY, INPUT)
    expected = bytes.fromhex('56341200 00000000') + bytes([
        int(bool(points)), int(state == 1), int(state == 2), 1, 1, 0, 0, 1, 1, 1,
    ])
    assert bytes(m.u.mem_read(OUTPUT, ADAPTER_INFO_BYTES)) == expected
    assert m.read_words(GEOMETRY + 0xc, 1) == (len(points),)
    copied = [struct.unpack('<ii', m.u.mem_read(BUFFER + i * POINT_BYTES, POINT_BYTES))
              for i in range(len(points))]
    assert copied == points
    return {'state_input': state, 'adapter_info_hex': expected.hex(), 'points': copied}


def inspect(path):
    elf = SavedELF(path, PATHFINDER_SHA256)
    for address, word in WORDS.items():
        if elf.word(address) != word:
            raise ValueError('Changed ARM word at %#x' % address)
    for site, target in BRANCHES.items():
        if elf.arm_bl_target(site) != target:
            raise ValueError('Changed ARM call at %#x' % site)
    # Constructor installs this concrete PSF adapter; vptr +0x18 handles areas,
    # vptr +0x08 handles base edges. All are relative relocations at base zero.
    vptr = 0x1708050
    assert elf.word(vptr + 0x18) == 0x2a7ff4
    assert elf.word(vptr + 0x08) == 0x2a819c
    assert elf.word(0x2a8198) == (vptr - 8 - 0x173cd30) & WORD_MASK
    # A tail branch continues from the KDK wrapper into the area facade.
    tail = elf.word(0xad9d14)
    assert tail == 0xeadf265e
    records = [(0x08123456, 11, 22, 33, 44), (0x09010203, 55, 66, 77, 88)]
    actual, calls = check_area(elf, records=records)
    assert actual == [(0x00123456, 11, 44, 33, 22), (0x01010203, 55, 88, 77, 66)]
    assert PSF_SPATIAL_QUERY in calls
    assert check_area(elf, records=())[0] == []
    assert check_area(elf, query_success=False)[0] == []
    _, calls = check_area(elf, supported=False)
    assert PSF_SPATIAL_QUERY not in calls
    gates = [check_load_gate(elf, ok, n) for ok, n in
             [(False, 0), (True, 0), (True, 1), (True, 2)]]
    assert gates == [0, 0, 1, 1]
    edges = [check_edge(elf, state, points) for state, points in [
        (1, [(-100, 50), (0, 0), (250, -75)]), (2, [(10, 20), (30, 40)]), (0, []),
    ]]
    return {
        'sha256': elf.sha256, 'static_words': len(WORDS), 'direct_calls': len(BRANCHES),
        'area_record_bytes': AREA_RECORD_BYTES, 'area_records': actual,
        'load_gate_results': gates, 'edge_vectors': edges,
        'cases_passed': 11,
        'mocks': ['PSF support gate', 'PSF spatial query', 'base edge loader',
                  'area wrapper for load-gate cases', 'trace enablement', 'delete'],
        'not_verified': ['real PSF bytes or filesystem reads', 'full graph/route construction',
                         'frame rendering', 'live HU behavior', 'CarPlay injection ABI'],
    }


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('pathfinder', type=Path)
    args = parser.parse_args()
    print(json.dumps(inspect(args.pathfinder), indent=2))
