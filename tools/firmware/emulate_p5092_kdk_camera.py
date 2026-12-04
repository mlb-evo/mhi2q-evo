#!/usr/bin/env python3
"""Run saved P5092 fixed camera ARM locally; no HU, GL or camera fitting.

Only C math, allocation, strings and guard bookkeeping are mocked by RoadMachine.
Projection, look-at and matrix multiplication execute as original instructions.
The camera object is synthetic: centered frustum and explicit world up.
Projection scaling executes the original absolute-scale setter.
"""
import math
from pathlib import Path
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.emulate_p5092_kdk_road import RoadMachine, float_word
from tools.firmware.emulate_p5092_kdk_input import OBJECT, INPUT

STATIC_MATRICES = 0x85083C
PERSPECTIVE = 0x851050
LOOK_AT = 0x850904
SET_FRUSTUM = 0x85034C
SET_SCALE = 0xAB9C48
CAMERA_SCALE = 0x1CC
TANF = 0x6F0C8
VIEW = 0xD4
PROJECTION = 0x114
ASPECT = 0x1A8
NORMAL_BUILDER = 0x137ED68
RECEIVE_MATRICES = 0x137E9A0
WORDS = {
    0x851058: 0xEDD07A6A, 0x851044: 0xEBFFFED1,
    0x850C24: 0xEBE07927, 0x850D70: 0x3C8EFA35,
    0x850B60: 0xEB309DD6, 0x850B6C: 0xEBFFFDF6,
    0x850904: 0xE92D41F0, 0x850824: 0xED857A53,
    0x137ED80: 0xEBD3464A, 0x137F0F8: 0xEBFFFE28,
    0xAB9CAC: 0xE58461CC, 0xAB9D08: 0xEB26F96C,
    0xAC5508: 0xEBF62ED0, 0xAC5520: 0xEBF62CF7,
}


def column_major(values):
    return [values[row * 4 + col] for col in range(4) for row in range(4)]


def build(elf, eye, target, up, angle, near_d, far_d, width, height, projection_scale=1):
    for address, expected in WORDS.items():
        if elf.word(address) != expected:
            raise ValueError('Changed camera instruction at %#x' % address)
    m = RoadMachine(elf)
    m.mocks[TANF] = lambda: m.unary(math.tan)
    m.execute(STATIC_MATRICES)
    m.floats(OBJECT + ASPECT, width / height)
    m.execute(PERSPECTIVE, OBJECT, *map(float_word, (angle, near_d, far_d)))
    m.floats(OBJECT + CAMERA_SCALE, 1)
    m.execute(SET_SCALE, OBJECT, float_word(projection_scale))
    m.floats(INPUT, *eye, *target, *up)
    combined = []
    from unicorn import UC_HOOK_CODE

    def capture(uc, address, size, unused):
        if address == SET_FRUSTUM:
            combined.append(list(struct.unpack('<16f', m.u.mem_read(m.args()[1], 64))))

    m.u.hook_add(UC_HOOK_CODE, capture)
    m.execute(LOOK_AT, OBJECT, INPUT, INPUT + 12, INPUT + 24)
    assert len(combined) == 1
    view = column_major(struct.unpack('<16f', m.u.mem_read(OBJECT + VIEW, 64)))
    normals = []

    def receive_normal():
        _, model, normal, _ = m.args()
        assert list(struct.unpack('<16f', m.u.mem_read(model, 64))) == list(struct.unpack('<16f', m.u.mem_read(OBJECT + VIEW, 64)))
        normals.append(column_major(struct.unpack('<16f', m.u.mem_read(normal, 64))))
        m.ret()

    m.mocks[RECEIVE_MATRICES] = receive_normal
    m.execute(NORMAL_BUILDER, OBJECT + 0x600, OBJECT)
    assert len(normals) == 1
    return {
        'view': view,
        'projection': column_major(struct.unpack('<16f', m.u.mem_read(OBJECT + PROJECTION, 64))),
        'view_projection': column_major(combined[0]),
        'normal': normals[0],
    }
