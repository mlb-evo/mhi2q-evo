#!/usr/bin/env python3
"""Execute saved KDK camera transition arithmetic in local Unicorn only.

Look-at and projection-scale setters are output receivers; interpolation and
radius correction execute native ARM. The imported clock is a synthetic input.
No PSF, HU, GL or firmware process is started.
"""
import math
from pathlib import Path
import struct
import sys
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.emulate_p5092_kdk_road import RoadMachine
from tools.firmware.emulate_p5092_kdk_input import OBJECT, INPUT, OUTPUT, Machine

START_TRANSITION = 0xABBEBC
SAMPLE_TRANSITION = 0xABB3E8
SAMPLE_NOW = 0xABBD34
TIMER_NOW = 0x70394
LOOK_AT = 0x850904
SET_SCALE = 0xAB9C48
CAMERAS = INPUT + 0x8000
CAMERA_BYTES = 0x224
EYE = 0x154
TARGET = 0x160
SCALE = 0x1CC
DURATION = 0x38
STARTED = 0x3C
ACTIVE = 0x40
PATH_COUNT = 0x50
WORDS = {
    START_TRANSITION: 0xE92D4070,
    0xABBEC8: 0xE580203C, 0xABBED0: 0xE5841038,
    0xABBED4: 0xE5C03040, 0xABBAD4: 0xE0602002,
    0xABBB10: 0x1E878A27, 0xABBB3C: 0xE5C52040,
    0xABBCC8: 0xEE478A88, 0xABBCD4: 0xEEC87A8F,
    0xABBD40: 0xEBD6D193,
}


def sample(elf, source, destination, started, now, duration):
    for address, word in WORDS.items():
        if elf.word(address) != word:
            raise ValueError('Changed camera transition instruction at %#x' % address)
    m = RoadMachine(elf)
    m.words(OBJECT + 8, CAMERAS)
    m.words(OBJECT + PATH_COUNT, 0)  # temporal two-camera branch, no path keys
    for index, pose in enumerate((source, destination)):
        at = CAMERAS + index * CAMERA_BYTES
        m.floats(at + EYE, *pose['eye'])
        m.floats(at + TARGET, *pose['target'])
        m.floats(at + SCALE, pose['scale'])
    received = {}

    def look_at():
        camera, eye, target, up = m.args()
        assert camera == OUTPUT
        for name, pointer in (('eye', eye), ('target', target), ('up', up)):
            received[name] = list(struct.unpack('<3f', m.u.mem_read(pointer, 12)))
        m.ret()

    def scale():
        camera, bits, _, _ = m.args()
        assert camera == OUTPUT
        received['scale'] = struct.unpack('<f', struct.pack('<I', bits))[0]
        m.ret()

    m.mocks[LOOK_AT] = look_at
    m.mocks[SET_SCALE] = scale
    m.mocks[TIMER_NOW] = lambda: m.ret(now & 0xffffffff)
    m.execute(START_TRANSITION, OBJECT, duration, started)
    assert m.read_words(OBJECT + DURATION, 2) == (duration, started)
    m.execute(SAMPLE_NOW, OBJECT, OUTPUT)
    received['active'] = bool(m.u.mem_read(OBJECT + ACTIVE, 1)[0])
    if not all(math.isfinite(x) for key in ('eye', 'target') for x in received[key]):
        raise ValueError('Nonfinite native camera')
    return received

PROPAL_SHA256 = 'd87bdcf5bbcc178ac489190225dcadb63162a1c9f5437c36d6d625671ad1bf52'
PROPAL_TIMER_NOW = 0x2AC88
CLOCK_GETTIME = 0x11C3C


def check_clock(elf):
    if elf.word(PROPAL_TIMER_NOW) != 0xE52DE004 or elf.word(0x2ACB8) != 0xE3A00FFA:
        raise ValueError('Changed Propal clock conversion')
    results = []
    for seconds, nanos in ((0, 0), (0, 999999), (1, 123456789), (100, 999999999), (4294967, 999000000)):
        m = Machine(elf)

        def clock_gettime():
            clock, output, _, _ = m.args()
            assert clock == 2
            m.words(output, seconds, nanos)
            m.ret(0)

        m.mocks[CLOCK_GETTIME] = clock_gettime
        m.run(PROPAL_TIMER_NOW)
        value = m.u.reg_read(m.regs[0])
        assert value == (seconds * 1000 + nanos // 1000000) & 0xffffffff
        results.append({'seconds': seconds, 'nanoseconds': nanos, 'native_ms': value})
    return results


def renderer_schedule(elf, duration, steps):
    """Execute the renderer's timer/two-camera setup with output receivers.

    Native scheduling arithmetic and call arguments execute ARM. Camera array
    ownership, timer service and later pose-copy logic are receivers, not an
    end-to-end controller run or a claim of native arrow-window motion.
    """
    from unicorn.arm_const import UC_ARM_REG_R4, UC_ARM_REG_R8, UC_ARM_REG_R10
    from tools.firmware.emulate_p5092_kdk_input import STOP
    setup = 0xAAEC58
    add_cameras_end = 0xAAECB4
    start = 0xAAED4C
    start_end = 0xAAED5C
    timer_getter = 0x6F7AC
    divide = 0x7082C
    clear = 0xAAA7A0
    append = 0xAAC804
    begin = 0xABBF44
    timer = INPUT + 0x1000
    timer_vtable = INPUT + 0x1100
    timer_callback = INPUT + 0x1200
    config = INPUT
    interpolator = OBJECT + 0x82C
    cameras = OUTPUT
    if elf.word(setup) != 0xE594310C or elf.word(start_end - 4) != 0xEB003479:
        raise ValueError('Changed renderer camera schedule')
    m = RoadMachine(elf)
    m.words(OBJECT + 0x10C, config)
    m.words(OBJECT + 0x230, cameras)
    m.words(config + 0x59C, duration, steps)
    m.words(timer, timer_vtable)
    m.words(timer_vtable + 0x20, timer_callback)
    received = {'cameras': []}

    def timer_start():
        instance, settings, _, _ = m.args()
        assert instance == timer and settings == OBJECT + 0x890
        received['interval'] = m.read_words(settings + 4, 1)[0]
        m.ret()

    def append_camera():
        instance, camera, _, _ = m.args()
        assert instance == interpolator
        received['cameras'].append(camera - cameras)
        m.ret()

    def begin_animation():
        instance, value, _, _ = m.args()
        assert instance == interpolator
        received['duration'] = value
        m.ret()

    m.mocks[timer_getter] = lambda: m.ret(timer)
    m.mocks[divide] = lambda: m.ret(m.args()[0] // m.args()[1])
    m.mocks[timer_callback] = timer_start
    m.mocks[clear] = lambda: m.ret()
    m.mocks[append] = append_camera
    m.mocks[begin] = begin_animation
    for end in (add_cameras_end, start_end):
        m.mocks[end] = lambda: m.u.reg_write(m.pc, STOP)
    m.u.reg_write(UC_ARM_REG_R4, OBJECT)
    m.u.reg_write(UC_ARM_REG_R8, 1)
    m.execute(setup)
    m.u.reg_write(UC_ARM_REG_R10, interpolator)
    m.execute(start)
    assert received == {'interval': duration // steps, 'duration': duration,
                        'cameras': [0, 0x288]}
    return received
