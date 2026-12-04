#!/usr/bin/env python3
"""Recover KDK area-corner fitting inputs from the native caller's ARM slice.

Explicit maneuver-area fields and affine matrix; no PSF geometry extraction or
complete maneuver classifier. Array growth is a receiver; corner arithmetic,
float conversion, order and coordinate transforms execute in saved ARM.
"""
from pathlib import Path
import struct
import sys
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.emulate_p5092_kdk_road import RoadMachine
from tools.firmware.emulate_p5092_kdk_input import OBJECT, INPUT, OUTPUT, STACK
from tools.firmware.emulate_p5092_kdk_camera import column_major

AREA_BEGIN = 0xAC7058
AREA_END = 0xAC731C
RESIZE_3D = 0xABE884
ARRAY_DATA = 8
ARRAY_COUNT = 12
WORDS = {AREA_BEGIN: 0xEDDA0B00, 0xAC7060: 0xEEF78BE0,
         0xAC7098: 0xED9A8A04, 0xAC70F8: 0xED9ABA06,
         0xAC7134: 0xEE38BA0B, 0xAC717C: 0xEE399A2A,
         0xAC71D8: 0xEB26C44C, 0xAC7300: 0xEB26C402}


def area_points(elf, origin, first, second, matrix):
    from unicorn.arm_const import UC_ARM_REG_R4, UC_ARM_REG_R9, UC_ARM_REG_R10
    for at, word in WORDS.items():
        assert elf.word(at) == word, hex(at)
    m = RoadMachine(elf)
    storage, transform = OUTPUT + 0x1000, INPUT + 0x1000
    m.u.mem_write(INPUT, struct.pack('<2d4i', *origin, *first, *second))
    m.floats(transform, *column_major(matrix))
    m.words(OBJECT + 0x38, transform)
    m.words(STACK + 0x48, storage)
    m.words(STACK + 0x4C, 0)
    m.words(STACK + 0x2C, STACK + 0x40)
    m.words(STACK + 0x30, STACK + 0xCC)
    m.words(STACK + 0x3C, STACK + 0xCC)
    m.u.reg_write(m.sp, STACK)
    m.u.reg_write(UC_ARM_REG_R4, OBJECT)
    m.u.reg_write(UC_ARM_REG_R9, STACK + 0xDC)
    m.u.reg_write(UC_ARM_REG_R10, INPUT)
    sizes = []

    def resize():
        target, count, _, _ = m.args()
        assert target == STACK + 0x40 and 1 <= count <= 4
        sizes.append(count)
        m.words(target + ARRAY_COUNT, count)
        m.ret(target)

    m.mocks[RESIZE_3D] = resize
    m.u.emu_start(AREA_BEGIN, AREA_END, count=10000)
    assert m.u.reg_read(m.pc) == AREA_END and sizes == [1, 2, 3, 4], (hex(m.u.reg_read(m.pc)), sizes)
    return [list(struct.unpack('<3f', m.u.mem_read(storage + i*12, 12))) for i in range(4)]

# Native caller ABI, not CarPlay or PSF wire values.
SELECT_SINGLE = 0xAC6774
SELECT_SCALE = 0xAB9C48
SELECT_ANCHOR = 0xAC5254
SELECT_SEARCH = 0xAC57D0


def selection(elf, cfg, origin, first, second, matrix, raw_type=0, complex_flag=False):
    """Execute the complete caller with inline maneuver data and receiver outputs.

    Pose/search, array allocation/destruction and unavailable edge lookups are
    receivers. Native control flow, inline type/flag reads, XML boundary getter,
    rectangle construction and transforms execute. Raw types are not assigned
    CarPlay names here, and external per-maneuver override data are absent.
    """
    assert elf.word(SELECT_SINGLE) == 0xE92D4FF0
    assert elf.arm_bl_target(0xAC73BC) == SELECT_SEARCH
    m = RoadMachine(elf)
    data, record, config, extra, header, camera, transform, polygon = [INPUT+i*0x1000 for i in range(1,9)]
    m.words(OBJECT + 0x14, data)
    m.words(OBJECT + 0x20, header)
    m.words(header + ARRAY_DATA, camera)
    width, height = cfg['viewport']
    m.words(OBJECT + 0x2C, width, height)
    m.words(OBJECT + 0x38, transform)
    m.words(OBJECT + 0x3C, config)
    m.floats(transform, *column_major(matrix))
    m.words(data + 0xBC, record, 1)
    m.words(record + 8, raw_type)
    m.words(record + 0x30, 12, 34)  # explicit fixture anchor, not decoded PSF
    m.u.mem_write(record + 0x64, bytes([int(complex_flag)]))
    m.u.mem_write(record + 0x68, struct.pack('<2d4i', *origin, *first, *second))
    m.words(data + 0x30, extra, 1)
    m.u.mem_write(extra + 0x21, b'\0')
    m.words(extra + 0x64, 1)
    m.floats(config + 0x490, cfg['CameraScale'])
    for offset, name in ((0x4A0, 'SingleManeuverPosition'), (0x4A8, 'ComplexManeuverPosition'),
                         (0x4B0, 'RoundaboutManeuverPosition'), (0x57C, 'ComplexManeuverScaleRange')):
        m.floats(config + offset, *cfg[name])
    boundary = cfg['ComplexManeuverBoundary']
    m.words(config + 0x540, 0x17153E8, config + 0x558, polygon, len(boundary), len(boundary))
    m.floats(polygon, *(v for point in boundary for v in point))
    events = []

    def scale():
        instance, bits, _, _ = m.args()
        assert instance == camera
        m.words(instance + 0x1CC, bits)
        m.ret()

    def anchor():
        _, point, index, instance = m.args()
        assert index == 0 and instance == camera
        sp = m.u.reg_read(m.sp)
        events.append(dict(event='anchor', pixel_offsets=list(struct.unpack('<2f', m.u.mem_read(sp,8))),
                           point=list(struct.unpack('<3f', m.u.mem_read(point,12)))))
        m.ret()

    def search():
        _, instance, boundary_array, point_array = m.args()
        assert instance == camera
        sp = m.u.reg_read(m.sp)
        points, count = m.read_words(point_array + ARRAY_DATA, 2)
        bounds, bounds_count = m.read_words(boundary_array + ARRAY_DATA, 2)
        assert count == 4 and bounds_count == len(boundary)
        events.append(dict(event='search', scales=list(struct.unpack('<3f', m.u.mem_read(sp,12))),
                           pixel_offsets=list(struct.unpack('<2f', m.u.mem_read(sp+24,8))),
                           points=[list(struct.unpack('<3f', m.u.mem_read(points+12*i,12))) for i in range(count)],
                           boundary=[list(struct.unpack('<2f', m.u.mem_read(bounds+8*i,8))) for i in range(bounds_count)]))
        m.ret(1)

    def resize(stride):
        instance, count, _, _ = m.args()
        pointer, old_count, capacity = m.read_words(instance + ARRAY_DATA, 3)
        assert count <= 16
        if capacity < count:
            previous = pointer
            pointer, capacity = m.heap, 16
            m.heap += capacity*stride
            if old_count:
                m.u.mem_write(pointer, bytes(m.u.mem_read(previous, old_count*stride)))
        m.words(instance + ARRAY_DATA, pointer, count, capacity)
        m.ret(instance)

    m.mocks.update({SELECT_SCALE:scale, SELECT_ANCHOR:anchor, SELECT_SEARCH:search,
                    0xAA940C:lambda:m.ret(), 0xAA949C:lambda:m.ret(),
                    0xABE734:lambda:resize(8), RESIZE_3D:lambda:resize(12),
                    0xACB1D0:lambda:m.ret(0), 0xACD998:lambda:m.ret(0)})
    m.execute(SELECT_SINGLE, OBJECT, 0, 0)
    return events
