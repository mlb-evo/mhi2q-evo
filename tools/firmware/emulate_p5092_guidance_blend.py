#!/usr/bin/env python3
"""Execute the saved P5092 GuidanceView opacity slices; no HU, GPU or PSF.

Entry starts at the alpha evaluator after the first-tick timer latch. Stop at
its common continuation. Clock input and completion callback are receivers;
subtraction, float conversion/division, alpha update and clamp execute ARM.
Mode selection, drawing callbacks and native lifecycle are outside this proof.
"""
import struct
from tools.firmware.emulate_p5092_kdk_road import RoadMachine
from tools.firmware.emulate_p5092_kdk_input import OBJECT, INPUT, OUTPUT, STOP, Machine

FADE_IN = 0xA5CE04
FADE_OUT = 0xA5CE90
CONTINUE = 0xA5C9F8
TICK_COUNT = 0x6FAB8
START_TIMER = 0x57B804
ELAPSED_TIMER = 0x57B7EC
MODE = 0x1F4
TIMER = 0x1F8
STATE = 0x204
DURATION = 0x214
ALPHA = 0x224
INITIAL = 0x230
CALLBACK = 0x24C
NATIVE_FADE_IN = 2
NATIVE_FADE_OUT = 1
WORDS = {FADE_IN: 0xE0852103, FADE_OUT: 0xE0852003,
         0xA5D28C: 0xEEC77A27, 0xA5D290: 0xEE388A27,
         0xA5D334: 0xEE388A67, 0x57B7FC: 0xE0630000}


def sample(elf, initial, start, now, duration, appearing, mode=0):
    from unicorn.arm_const import UC_ARM_REG_R3, UC_ARM_REG_R5
    for address, expected in WORDS.items():
        if elf.word(address) != expected:
            raise ValueError('Changed GuidanceView instruction at %#x' % address)
    m = RoadMachine(elf)
    offset = mode * 4
    m.words(OBJECT + MODE, mode)
    m.words(OBJECT + DURATION + offset, duration)
    m.words(OBJECT + STATE + offset, NATIVE_FADE_IN if appearing else NATIVE_FADE_OUT)
    m.floats(OBJECT + INITIAL + offset, initial)
    m.words(OBJECT + CALLBACK, INPUT)
    m.words(INPUT, INPUT + 0x100)
    m.words(INPUT + 0x100, OUTPUT)
    callbacks = []
    m.mocks[OUTPUT] = lambda: (callbacks.append(True), m.ret())
    m.mocks[CONTINUE] = lambda: m.u.reg_write(m.pc, STOP)
    m.mocks[TICK_COUNT] = lambda: m.ret(start)
    m.execute(START_TIMER, OBJECT + TIMER + offset)
    m.mocks[TICK_COUNT] = lambda: m.ret(now)
    m.u.reg_write(UC_ARM_REG_R5, OBJECT)
    m.u.reg_write(UC_ARM_REG_R3, mode)
    m.execute(FADE_IN if appearing else FADE_OUT)
    alpha = struct.unpack('<f', m.u.mem_read(OBJECT + ALPHA + offset, 4))[0]
    return {'alpha': alpha, 'active': bool(m.read_words(OBJECT + STATE + offset, 1)[0]),
            'callback': bool(callbacks)}


def check_clock(propal):
    # ThreadHelper delegates through PDStdOperations' PLT to the recovered body.
    # Execute both native bodies; only dynamic binding and clock_gettime input
    # are receivers. Both hashes are checked by the caller.
    thread_tick = 0x26E88
    operations_plt = 0x1268C
    operations_tick = 0x4BB0C
    clock_gettime = 0x11C3C
    if propal.word(thread_tick) != 0xEAFFADFF or propal.word(operations_tick) != 0xE52DE004:
        raise ValueError('Changed ThreadHelper clock chain')
    results = []
    for seconds, nanos in ((0, 0), (1, 999999), (1, 1000000), (123, 999999999), (4294967, 296000000)):
        m = Machine(propal)
        m.mocks[operations_plt] = lambda: m.u.reg_write(m.pc, operations_tick)
        def read_clock():
            clock, output, _, _ = m.args()
            assert clock == 2
            m.words(output, seconds, nanos)
            m.ret()
        m.mocks[clock_gettime] = read_clock
        actual = m.run(thread_tick)
        expected = (seconds * 1000 + nanos // 1000000) & 0xffffffff
        assert actual == expected, (actual, expected)
        results.append({'seconds': seconds, 'nanos': nanos, 'milliseconds': actual})
    return results
