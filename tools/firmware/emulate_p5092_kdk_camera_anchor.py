#!/usr/bin/env python3
"""Execute native KDK anchor camera construction/recentering in saved ARM.

Full 0xac5254 including viewport/inverse-plane cache and unprojection. XML
parser and maneuver/anchor/heading selection are not executed. C math/imports
are receivers, with _FSin quadrant 0/1 explicitly supplying sin/cos. No GPU/HU.
"""
from pathlib import Path
import math
import struct
import sys
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.emulate_p5092_kdk_camera import column_major, STATIC_MATRICES, TANF, PERSPECTIVE, SET_SCALE
from tools.firmware.emulate_p5092_kdk_road import RoadMachine, float_word
from tools.firmware.emulate_p5092_kdk_input import OBJECT, INPUT, OUTPUT, STACK

ANCHOR_CAMERA = 0xAC5254
SINCOS = 0x6F800
WORDS = {ANCHOR_CAMERA: 0xE92D4FF0, 0xAC5260: 0xED939A86,
         0xAC52F0: 0xEBD6A942, 0xAC5300: 0xEBD6A93E,
         0xAC55C8: 0xEBFFB0E1, 0xAC5634: 0xEB26CB21,
         0xAC5784: 0xEBF62C5E}


def f32(value):
    return struct.unpack('<f', struct.pack('<f', value))[0]


def build(elf, cfg, width, height, anchor, yaw, scale, position):
    for at, word in WORDS.items():
        assert elf.word(at) == word, hex(at)
    m = RoadMachine(elf)
    m.execute(STATIC_MATRICES)
    camera, point = OUTPUT, INPUT + 0x900
    m.words(OBJECT + 0x3C, INPUT)
    m.words(OBJECT + 0x2C, width, height)
    for offset, key in ((0x48C, 'CameraAngle'), (0x498, 'CameraNearD'), (0x49C, 'CameraFarD')):
        m.floats(INPUT + offset, cfg[key])
    m.floats(INPUT + 0x428, *cfg['CameraPosition'], *cfg['CameraTarget'], 0, 0, 1)
    m.floats(camera + 0x1A8, width / height)
    m.floats(camera + 0x1CC, 1)
    m.floats(camera + 0x218, yaw)
    m.floats(point, *anchor)
    m.mocks[TANF] = lambda: m.unary(math.tan)

    def sincos():
        _, quadrant, _, _ = m.args()
        assert quadrant in (0, 1)
        m.unary(math.cos if quadrant else math.sin)

    m.mocks[SINCOS] = sincos
    # Establish a valid cached base projection with native methods before
    # entering the anchor helper with an already-active nonunit scale.
    m.execute(PERSPECTIVE, camera, *map(float_word,
              (cfg['CameraAngle'], cfg['CameraNearD'], cfg['CameraFarD'])))
    m.execute(SET_SCALE, camera, float_word(scale))
    # Native caller 0xac5e3c..0xac5e6c converts XML fractions to pixel offsets.
    m.floats(STACK, f32(f32(f32(position[0]) - .5) * width),
             f32(f32(f32(position[1]) - .5) * height))
    m.execute(ANCHOR_CAMERA, OBJECT, point, 0, camera)
    def values(offset, count):
        return list(struct.unpack('<' + 'f' * count, m.u.mem_read(camera + offset, 4 * count)))
    return dict(eye=values(0x154, 3), target=values(0x160, 3), scale=values(0x1CC, 1)[0],
                view=column_major(values(0xD4, 16)), projection=column_major(values(0x114, 16)))
