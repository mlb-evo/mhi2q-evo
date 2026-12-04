#!/usr/bin/env python3
"""Execute the bounded scale-search branch of native KDK camera fitting.

Local saved ARM only. Points/boundary are synthetic caller inputs. Scale-only
fixtures disable anchor positioning with native FLT_MAX sentinels and replace
viewport-cache refresh with a receiver. Explicit-anchor fixtures execute that
branch including cache refresh/unprojection. No recovered classifier or complete
camera fit claim.
"""
from pathlib import Path
import struct
import sys
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.emulate_p5092_kdk_camera import build, column_major, STATIC_MATRICES
from tools.firmware.emulate_p5092_kdk_road import RoadMachine
from tools.firmware.emulate_p5092_kdk_input import OBJECT, INPUT, OUTPUT, STACK

SEARCH = 0xAC57D0
REFRESH_VIEWPORT = 0xAB1A34
RECENTER = 0xAC5254
SCALE = 0x1CC
VIEWPORT = 0x280
FLOAT_MAX = 3.4028234663852886e38
WORDS = {SEARCH: 0xE92D4FF0, 0xAC5830: 0xE3A01031,
         0xAC58B0: 0xEBFFAFEB, 0xAC5938: 0xEB0F672B,
         0xAC5A78: 0xE2511001, 0xAC5BD8: 0x7F7FFFFF}


def fit(elf, camera_settings, width, height, polygon, points, start, minimum, maximum,
        fallback, clamp, anchor=None, yaw=0, position=None):
    for at, word in WORDS.items():
        assert elf.word(at) == word, hex(at)
    cfg = camera_settings
    matrices = build(elf, cfg['CameraPosition'], cfg['CameraTarget'], (0, 0, 1),
                     cfg['CameraAngle'], cfg['CameraNearD'], cfg['CameraFarD'], width, height)
    m = RoadMachine(elf)
    m.execute(STATIC_MATRICES)
    camera, boundary, source = OUTPUT + 0x1000, INPUT + 0x100, INPUT + 0x200
    m.floats(camera + 0xD4, *column_major(matrices['view']))
    m.floats(camera + 0x114, *column_major(matrices['projection']))
    m.words(camera + VIEWPORT, width, height)
    m.floats(camera + SCALE, 1)
    m.words(OBJECT + 0x2C, width, height)
    m.words(OBJECT + 0x3C, INPUT + 0x1000)
    m.floats(INPUT + 0x1490, fallback)
    assert len(polygon) <= 16 and len(points) <= 128
    m.words(boundary + 8, INPUT + 0x400, len(polygon), len(polygon))
    m.floats(INPUT + 0x400, *(v for x, y in polygon for v in (x * width, y * height)))
    m.words(source + 8, INPUT + 0x600, len(points), len(points))
    m.floats(INPUT + 0x600, *(v for p in points for v in p))
    scales = []

    def refresh():
        instance, w, h, _ = m.args()
        assert instance == camera and (w, h) == (width, height)
        scales.append(struct.unpack('<f', m.u.mem_read(camera + SCALE, 4))[0])
        m.ret()

    def unexpected_recenter():
        raise AssertionError('Optional anchor path unexpectedly entered')

    if anchor is None:
        m.mocks[REFRESH_VIEWPORT] = refresh
        m.mocks[RECENTER] = unexpected_recenter
    else:
        import math
        from unicorn import UC_HOOK_CODE
        from tools.firmware.emulate_p5092_kdk_camera import TANF, SET_SCALE
        assert position is not None
        m.floats(INPUT + 0x1428, *cfg['CameraPosition'], *cfg['CameraTarget'], 0, 0, 1)
        for offset, key in ((0x48C, 'CameraAngle'), (0x498, 'CameraNearD'), (0x49C, 'CameraFarD')):
            m.floats(INPUT + 0x1000 + offset, cfg[key])
        m.floats(camera + 0x1A8, width / height)
        m.floats(camera + 0x218, yaw)
        m.mocks[TANF] = lambda: m.unary(math.tan)
        def sincos():
            _, quadrant, _, _ = m.args()
            assert quadrant in (0, 1)
            m.unary(math.cos if quadrant else math.sin)
        m.mocks[0x6F800] = sincos
        def capture_scale(uc, at, size, data):
            if at == SET_SCALE and m.u.reg_read(m.lr) in (0xAC5814, 0xAC59CC, 0xAC5A60, 0xAC5ADC):
                scales.append(struct.unpack('<f', struct.pack('<I', m.args()[1]))[0])
        m.u.hook_add(UC_HOOK_CODE, capture_scale)
    m.u.reg_write(m.sp, STACK)
    m.floats(STACK, start, minimum, maximum)
    m.words(STACK + 12, int(clamp), 0, 0)
    if anchor is None:
        m.floats(STACK + 24, FLOAT_MAX, FLOAT_MAX)
    else:
        from tools.firmware.emulate_p5092_kdk_camera_anchor import f32
        m.floats(INPUT + 0x1800, *anchor)
        m.words(STACK + 20, INPUT + 0x1800)
        m.floats(STACK + 24, f32(f32(f32(position[0]) - .5) * width),
                 f32(f32(f32(position[1]) - .5) * height))
    m.execute(SEARCH, OBJECT, camera, boundary, source)
    result = dict(accepted=m.u.reg_read(m.regs[0]),
                scale=struct.unpack('<f', m.u.mem_read(camera + SCALE, 4))[0], scales=scales)

    if anchor is not None:
        result['eye'] = list(struct.unpack('<3f', m.u.mem_read(camera + 0x154, 12)))
        result['target'] = list(struct.unpack('<3f', m.u.mem_read(camera + 0x160, 12)))
    return result
