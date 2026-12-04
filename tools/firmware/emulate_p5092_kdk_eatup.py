#!/usr/bin/env python3
"""Run hash-pinned P5092 polyline EatUp removal locally; no PSF, HU or GPU."""
from pathlib import Path
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.emulate_p5092_kdk_road import RoadMachine, float_word
from tools.firmware.emulate_p5092_kdk_input import OBJECT, INPUT

TRIM = 0xEA0540
POINT_POINTER = 8
POINT_COUNT = 12
POINT_BYTES = struct.calcsize('<fff')
WORDS = {
    TRIM: 0xE92D41F0,
    0xEA0544: 0xE3520000,
    0xEA05F0: 0xEE497A09,
    0xEA060C: 0xAAFFFFDE,
    0xEA06A0: 0xEE487A08,
    0xEA06C8: 0xEBFFFF87,
}


def trim(elf, points, distance, front):
    for address, word in WORDS.items():
        if elf.word(address) != word:
            raise ValueError('Changed polyline trim instruction at %#x' % address)
    machine = RoadMachine(elf)
    machine.words(OBJECT + POINT_POINTER, INPUT, len(points))
    for index, point in enumerate(points):
        machine.floats(INPUT + index * POINT_BYTES, *point)
    machine.execute(TRIM, OBJECT, float_word(distance), int(front))
    count = machine.read_words(OBJECT + POINT_COUNT, 1)[0]
    if count > len(points):
        raise ValueError('Native trim enlarged the point array')
    return [list(p) for p in struct.iter_unpack(
        '<fff', machine.u.mem_read(INPUT, count * POINT_BYTES))] if count else []

SET_EATUP = 0xAE5464
EATUP_DISTANCE = 0xAE5620
EDGE_LENGTH = 0xEB3CC0
EDGE_RECORD_BYTES = 0x88
EDGE_RECORDS = INPUT + 0x2000
STATE_INDEX = 0x30
STATE_FRACTION = 0x34
STATE_BASE = 0x38
EDGE_POINTER = 0x6C
EDGE_COUNT = 0x70
EDGE_ALTERNATE_FLAGS = (0x60, 0x64)
EDGE_ALTERNATE_LENGTH = 0x84


def eatup_request(elf, lengths, base, index, fraction, allow_reset, length_override=None, previous=(0, 0.0)):
    """Execute state update and distance accumulation, with supplied edge lengths.

    Edge-length calculation and the final trim are receivers here. This proves
    neither MR matching nor interpretation of the raw alternate-length fields.
    """
    for address, word in {SET_EATUP: 0xE3530000,
                          EATUP_DISTANCE: 0xE92D41F0,
                          0xAE56C4: 0xEE078A87}.items():
        if elf.word(address) != word:
            raise ValueError('Changed EatUp instruction at %#x' % address)
    machine = RoadMachine(elf)
    machine.words(OBJECT + POINT_COUNT, 3)
    machine.words(OBJECT + STATE_INDEX, previous[0], float_word(previous[1]), base)
    machine.words(OBJECT + EDGE_POINTER, EDGE_RECORDS, len(lengths))
    if length_override is not None:
        edge, flag, length = length_override
        machine.words(EDGE_RECORDS + edge * EDGE_RECORD_BYTES + EDGE_ALTERNATE_FLAGS[flag], 1)
        machine.floats(EDGE_RECORDS + edge * EDGE_RECORD_BYTES + EDGE_ALTERNATE_LENGTH, length)
    requests = []

    def edge_length():
        record = machine.args()[0]
        relative = record - EDGE_RECORDS
        assert relative % EDGE_RECORD_BYTES == 0
        machine.ret(float_word(lengths[relative // EDGE_RECORD_BYTES]))

    def receive_trim():
        _, bits, front, _ = machine.args()
        requests.append({'distance': struct.unpack('<f', struct.pack('<I', bits))[0],
                         'front': bool(front)})
        machine.ret()

    machine.mocks[EDGE_LENGTH] = edge_length
    machine.mocks[TRIM] = receive_trim
    machine.execute(SET_EATUP, OBJECT, index, float_word(fraction), int(allow_reset))
    changed = bool(machine.u.reg_read(machine.regs[0]))
    state_index = machine.read_words(OBJECT + STATE_INDEX, 1)[0]
    state_fraction = struct.unpack('<f', machine.u.mem_read(OBJECT + STATE_FRACTION, 4))[0]
    machine.execute(EATUP_DISTANCE, OBJECT, INPUT + 0x1000)
    assert len(requests) == 1
    return {'changed': changed, 'index': state_index,
            'fraction': state_fraction, 'trim': requests[0]}
