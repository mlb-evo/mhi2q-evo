#!/usr/bin/env python3
"""Execute saved P5092 ARM liveness decisions with synthetic clocks in Unicorn.

No native ELF execution, HU access, network, or OS socket calls. External calls
are intercepted; session-watchdog/server failure/list removal code is real ARM.
"""
import argparse
import json
from pathlib import Path
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.inspect_p5092_airplay_liveness import inspect, GOT_VA, PERIOD_TASKS_VA
from tools.firmware.inspect_p5092_airplay import EXPECTED_SHA256
from tools.firmware.inspect_p5092_wireless_path import SavedELF

NS = 1000000000


def run(elf, now, rx=0, last_rx=0, activity=0, last_activity=0, idle_since=0):
    from unicorn import Uc, UC_ARCH_ARM, UC_MODE_ARM, UC_HOOK_CODE
    from unicorn.arm_const import (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2,
                                  UC_ARM_REG_R3, UC_ARM_REG_SP, UC_ARM_REG_LR, UC_ARM_REG_PC)
    u = Uc(UC_ARCH_ARM, UC_MODE_ARM)
    u.mem_map(0, 0x100000)
    for va, offset, size in elf.segments:
        u.mem_write(va, elf.raw[offset:offset + size])
    u.mem_map(0x2000000, 0x10000)
    session, server, category, stack, stop = 0x2000000, 0x2004000, 0x2006000, 0x200d000, 0x200f000
    delegate, global_var, air_tunes, connection = 0x2007000, 0x2007100, 0x2007200, 0x2007300

    def put(at, value):
        u.mem_write(at, struct.pack('<I', value))

    def put64(at, value):
        u.mem_write(at, struct.pack('<Q', value))

    def get64(at):
        return struct.unpack('<Q', u.mem_read(at, 8))[0]

    put(GOT_VA + 0x1080, category)
    put(GOT_VA + 0x122c, category)
    put(category, 100)  # Suppress stock diagnostic calls only.
    put(session + 0xc, server)
    put(session + 0x20, delegate)
    put(session + 0x4c, 0x4444)
    for offset, value in ((0x1e8, rx), (0x1ec, last_rx), (0x1f0, activity), (0x1f4, last_activity)):
        put(session + offset, value)
    put64(session + 0x1f8, idle_since)
    put64(session + 0x218, idle_since)
    put64(session + 0x200, 30 * NS)
    put64(session + 0x220, 10 * NS)
    put(GOT_VA + 0x1e8c, global_var)
    put(global_var, air_tunes)
    put(air_tunes + 0x20, connection)
    put(connection + 0xc, 0)
    events = []

    def ret(value=0):
        u.reg_write(UC_ARM_REG_R0, value)
        u.reg_write(UC_ARM_REG_PC, u.reg_read(UC_ARM_REG_LR))

    def hook(m, address, size, data):
        if address == 0x1b064:  # UpTicks
            m.reg_write(UC_ARM_REG_R0, now & 0xffffffff)
            m.reg_write(UC_ARM_REG_R1, now >> 32)
            m.reg_write(UC_ARM_REG_PC, m.reg_read(UC_ARM_REG_LR))
        elif address == 0x19c9c:  # Run actual AirPlayReceiverServerControl.
            events.append('sessionDied')
            assert m.reg_read(UC_ARM_REG_R2) == 0x9e8fc
            assert m.reg_read(UC_ARM_REG_R3) == session
            m.reg_write(UC_ARM_REG_PC, 0x220d0)
        elif address == 0x194d4:  # CFEqual against exact saved constant object.
            ret(int(elf.string(m.reg_read(UC_ARM_REG_R0) + 8) ==
                    elf.string(m.reg_read(UC_ARM_REG_R1) + 8)))
        elif address == 0x18928:
            assert m.reg_read(UC_ARM_REG_R0) == (0xffffe5be)
            m.reg_write(UC_ARM_REG_PC, 0x316c8)
        elif address in (0x1b6f4, 0x19558):
            assert m.reg_read(UC_ARM_REG_R0) == connection
            events.append('HTTPConnectionStop' if address == 0x1b6f4 else 'CFRelease(connection)')
            ret()
        elif address in (0x19da4, 0x192ac):
            assert m.reg_read(UC_ARM_REG_R0) == 0x4444
            events.append('timer_cancel' if address == 0x19da4 else 'timer_release')
            ret()
        elif address == delegate:
            assert m.reg_read(UC_ARM_REG_R0) == session
            events.append('session_delegate')
            ret()
        elif not any(a <= address < b for a, b in (
                (PERIOD_TASKS_VA, 0x261a0), (0x220d0, 0x22240),
                (0x31684, 0x3174c), (0x2e7ac, 0x2e7f4))):
            raise ValueError('Unexpected execution at %#x' % address)

    u.hook_add(UC_HOOK_CODE, hook)
    for reg, value in ((UC_ARM_REG_R0, session), (UC_ARM_REG_SP, stack), (UC_ARM_REG_LR, stop)):
        u.reg_write(reg, value)
    u.emu_start(PERIOD_TASKS_VA, stop, count=10000, timeout=1000000)
    assert u.reg_read(UC_ARM_REG_PC) == stop
    result = {'events': events, 'idle_since_ns': get64(session + 0x1f8)}
    if events:
        assert events == ['sessionDied', 'HTTPConnectionStop', 'CFRelease(connection)',
                          'timer_cancel', 'timer_release', 'session_delegate']
        assert struct.unpack('<I', u.mem_read(air_tunes + 0x20, 4))[0] == 0
        assert struct.unpack('<I', u.mem_read(session + 0x4c, 4))[0] == 0
    return result


def screen_decision(elf, now, last_frame):
    """Execute actual screen deadline comparison and complete-frame clock update."""
    from unicorn import Uc, UC_ARCH_ARM, UC_MODE_ARM, UC_HOOK_CODE
    from unicorn.arm_const import (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R4,
                                  UC_ARM_REG_SP, UC_ARM_REG_LR, UC_ARM_REG_PC)
    u = Uc(UC_ARCH_ARM, UC_MODE_ARM)
    u.mem_map(0, 0x100000)
    for va, offset, size in elf.segments:
        u.mem_write(va, elf.raw[offset:offset + size])
    u.mem_map(0x2000000, 0x10000)
    stack, category, stop = 0x2008000, 0x2000000, 0x200f000
    for at, value in ((GOT_VA + 0x10c4, category), (category, 100),
                      (stack + 0x20, GOT_VA), (stack + 0x34, 0x10c4)):
        u.mem_write(at, struct.pack('<I', value))
    u.mem_write(stack + 0x40, struct.pack('<Q', last_frame))
    u.mem_write(stack + 0x48, struct.pack('<Q', 30 * NS))
    outcomes = []

    def hook(m, address, size, data):
        if address == 0x1b064:
            m.reg_write(UC_ARM_REG_R0, now & 0xffffffff)
            m.reg_write(UC_ARM_REG_R1, now >> 32)
            m.reg_write(UC_ARM_REG_PC, m.reg_read(UC_ARM_REG_LR))
        elif address in (0x2b3c8, 0x2b414, 0x2b310):
            outcomes.append(address)
            m.reg_write(UC_ARM_REG_PC, stop)
        elif not (0x2b4a0 <= address < 0x2b4ec or 0x2b800 <= address <= 0x2b808):
            raise ValueError('Unexpected screen execution %#x' % address)

    u.hook_add(UC_HOOK_CODE, hook)
    u.reg_write(UC_ARM_REG_SP, stack)
    u.emu_start(0x2b4a0, stop, count=1000, timeout=1000000)
    expired = outcomes == [0x2b414]
    assert outcomes == ([0x2b414] if now - last_frame > 30 * NS else [0x2b3c8])
    if expired:
        assert u.reg_read(UC_ARM_REG_R4) == 0xffffe5be
    outcomes.clear()
    u.emu_start(0x2b800, stop, count=1000, timeout=1000000)
    assert outcomes == [0x2b310]
    assert struct.unpack('<Q', u.mem_read(stack + 0x40, 8))[0] == now
    return {'expired': expired, 'refreshed_last_frame_ns': now}


def audio_receive(elf, stream_type, short_packet=False):
    """Real main/alt RTP loop and jitter Init/Get/Put, with session write watch.

    Socket/select, allocator, semaphores and PCM byte swapping are host stubs.
    The queue implementation and RTP header parsing execute saved instructions.
    """
    from unicorn import Uc, UC_ARCH_ARM, UC_MODE_ARM, UC_HOOK_CODE, UC_HOOK_MEM_WRITE
    from unicorn.arm_const import (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2,
                                  UC_ARM_REG_R3, UC_ARM_REG_SP, UC_ARM_REG_LR, UC_ARM_REG_PC)
    u = Uc(UC_ARCH_ARM, UC_MODE_ARM)
    u.mem_map(0, 0x100000)
    for va, offset, size in elf.segments:
        u.mem_write(va, elf.raw[offset:offset + size])
    u.mem_map(0x2000000, 0x40000)
    session, category, stack, stop, allocation = (
        0x2000000, 0x2006000, 0x200d000, 0x200f000, 0x2010000)
    context = session + (0x2d0 if stream_type == 100 else 0xb50)
    jitter = context + 0x20

    def put(at, value):
        u.mem_write(at, struct.pack('<I', value))

    def get(at):
        return struct.unpack('<I', u.mem_read(at, 4))[0]

    for at in (GOT_VA + 0x1080, GOT_VA + 0x1060):
        put(at, category)
    put(category, 100)
    put(context, session)
    put(context + 4, stream_type)
    put(context + 0xc, 4)  # command fd
    put(context + 0x10, 3)  # audio fd
    put(session + 0x1e8, 17)
    put(session + 0x1f0, 23)
    counter_writes, calls, selects = [], [], []
    # Independent network-order RTP vector, four PCM bytes.
    packet = bytes.fromhex('80600001000000640102030412345678')
    if short_packet:
        packet = packet[:11]

    def ret(value=0):
        u.reg_write(UC_ARM_REG_R0, value)
        u.reg_write(UC_ARM_REG_PC, u.reg_read(UC_ARM_REG_LR))

    def hook(m, address, size, data):
        redirects = {0x197b0: 0x2c7cc, 0x18910: 0x2cfe0, 0x1b3b8: 0x2c798}
        if address in redirects:
            calls.append(hex(redirects[address]))
            m.reg_write(UC_ARM_REG_PC, redirects[address])
        elif address == 0x1a944:  # memset
            m.mem_write(m.reg_read(UC_ARM_REG_R0), bytes([m.reg_read(UC_ARM_REG_R1)]) *
                        m.reg_read(UC_ARM_REG_R2))
            ret(m.reg_read(UC_ARM_REG_R0))
        elif address == 0x19414:  # malloc, exact stock node pool size
            assert m.reg_read(UC_ARM_REG_R0) == 0x1408c
            ret(allocation)
        elif address == 0x1b460:
            ret(0x7777)
        elif address in (0x1adb8, 0x19dbc, 0x1a470, 0x1aefc, 0x18cf4, 0x1b3a0):
            ret()
        elif address == 0x19a50:
            fdset = m.reg_read(UC_ARM_REG_R1)
            selects.append(len(selects))
            assert len(selects) <= 2
            m.mem_write(fdset, bytes(32))
            put(fdset, 1 << (3 if len(selects) == 1 else 4))
            ret(1)
        elif address == 0x1aa88:
            assert m.reg_read(UC_ARM_REG_R0) == 3
            m.mem_write(m.reg_read(UC_ARM_REG_R1), packet)
            put(m.reg_read(UC_ARM_REG_R3), len(packet))
            ret()
        elif address == 0x1b538:  # Swap16Mem only touches PCM, no session pointer
            target, count = m.reg_read(UC_ARM_REG_R0), m.reg_read(UC_ARM_REG_R1)
            assert target == allocation + 0x14 and count == 4
            pcm = bytes(m.mem_read(target, count))
            m.mem_write(target, b''.join(pcm[i:i + 2][::-1] for i in range(0, count, 2)))
            ret()
        elif address in (0x1b064, 0x190fc):
            ticks = 45 * NS if address == 0x1b064 else m.reg_read(UC_ARM_REG_R0) * 1000000
            m.reg_write(UC_ARM_REG_R0, ticks & 0xffffffff)
            m.reg_write(UC_ARM_REG_R1, ticks >> 32)
            m.reg_write(UC_ARM_REG_PC, m.reg_read(UC_ARM_REG_LR))
        elif not any(a <= address < b for a, b in (
                (0x261c4, 0x266bc), (0x2c798, 0x2c844),
                (0x2cfe0, 0x2d260), (0x2d3b4, 0x2d4a0))):
            raise ValueError('Unexpected audio execution %#x' % address)

    def writes(m, access, address, size, value, data):
        if any(address < session + offset + 4 and address + size > session + offset
               for offset in (0x1e8, 0x1f0)):
            counter_writes.append({'pc': hex(m.reg_read(UC_ARM_REG_PC)),
                                   'address': hex(address), 'value': value})

    u.hook_add(UC_HOOK_CODE, hook)
    u.hook_add(UC_HOOK_MEM_WRITE, writes)

    def execute(entry, args):
        for reg, value in zip((UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3), args):
            u.reg_write(reg, value)
        u.reg_write(UC_ARM_REG_SP, stack)
        u.reg_write(UC_ARM_REG_LR, stop)
        u.emu_start(entry, stop, count=50000, timeout=1000000)
        assert u.reg_read(UC_ARM_REG_PC) == stop
        assert u.reg_read(UC_ARM_REG_R0) == 0

    execute(0x2d3b4, (jitter, 48000, 4, 100))
    execute(0x261c4, (context,))
    sentinel = jitter + 0x10
    assert get(sentinel) == (sentinel if short_packet else allocation)
    if not short_packet:
        assert get(allocation + 0xc) == 100
        assert get(allocation + 0x10) == 0x01020304
        assert get(allocation + 0x5c8) == 4
    assert counter_writes == []
    assert (get(session + 0x1e8), get(session + 0x1f0)) == (17, 23)
    return {'stream_type': stream_type, 'short_packet': short_packet,
            'packet_queued': not short_packet, 'real_queue_calls': calls,
            'rxCount': 17, 'activityCount': 23, 'counter_writes': counter_writes}


def control_activity(elf, attached):
    """Execute the actual request-handler counter block, before CSeq parsing."""
    from unicorn import Uc, UC_ARCH_ARM, UC_MODE_ARM
    from unicorn.arm_const import UC_ARM_REG_R6, UC_ARM_REG_SP
    u = Uc(UC_ARCH_ARM, UC_MODE_ARM)
    u.mem_map(0, 0x100000)
    for va, offset, size in elf.segments:
        u.mem_write(va, elf.raw[offset:offset + size])
    u.mem_map(0x2000000, 0x10000)
    session, connection, stack = 0x2000000, 0x2004000, 0x200d000
    u.mem_write(connection + 0xf4, struct.pack('<I', session if attached else 0))
    u.mem_write(session + 0x1f0, struct.pack('<I', 23))
    u.reg_write(UC_ARM_REG_R6, connection)
    u.reg_write(UC_ARM_REG_SP, stack)
    u.emu_start(0x303bc, 0x303e4, count=100, timeout=1000000)
    counter = struct.unpack('<I', u.mem_read(session + 0x1f0, 4))[0]
    assert counter == (24 if attached else 23)
    return {'session_attached': attached, 'activityCount': counter}


def teardown_scope(elf, stream_type=None):
    """Execute stock stream-selection/full teardown; resource helpers are stubs."""
    from unicorn import Uc, UC_ARCH_ARM, UC_MODE_ARM, UC_HOOK_CODE
    from unicorn.arm_const import (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2,
                                  UC_ARM_REG_R3, UC_ARM_REG_SP, UC_ARM_REG_LR,
                                  UC_ARM_REG_PC, UC_ARM_REG_C1_C0_2, UC_ARM_REG_FPEXC)
    u = Uc(UC_ARCH_ARM, UC_MODE_ARM)
    u.mem_map(0, 0x100000)
    for va, offset, size in elf.segments:
        u.mem_write(va, elf.raw[offset:offset + size])
    u.mem_map(0x2000000, 0x10000)
    session, category, stack, stop = 0x2000000, 0x2006000, 0x200d000, 0x200f000
    dictionary, array, entry, global_var, done = (0x2007000 + i * 0x100 for i in range(5))

    def put(at, value):
        u.mem_write(at, struct.pack('<I', value))

    def get(at):
        return struct.unpack('<I', u.mem_read(at, 4))[0]

    put(GOT_VA + 0x1080, category)
    put(GOT_VA + 0x11e8, global_var)
    put(category, 100)
    put(global_var, session)
    put(session + 0x4c, 0x4444)
    put(session + 0x13d0, 0x5555)
    put(session + 0x1414, 0x6666)
    u.mem_write(done, b'\xff')
    events = []

    def ret(value=0):
        u.reg_write(UC_ARM_REG_R0, value)
        u.reg_write(UC_ARM_REG_PC, u.reg_read(UC_ARM_REG_LR))

    def hook(m, address, size, data):
        if address == 0x1b250:
            assert elf.string(m.reg_read(UC_ARM_REG_R2) + 8) == 'tearDownStreams'
            events.append('platform_tearDownStreams')
            ret()
        elif address in (0x1a578, 0x19270):
            ret(1)
        elif address == 0x1aed8:
            assert m.reg_read(UC_ARM_REG_R0) == dictionary
            ret(array)
        elif address == 0x19bc4:
            ret(1)
        elif address == 0x1aa58:
            assert m.reg_read(UC_ARM_REG_R0) == array
            put(m.reg_read(UC_ARM_REG_R3), 0)
            ret(entry)
        elif address == 0x19378:
            assert m.reg_read(UC_ARM_REG_R0) == entry
            ret(stream_type)
        elif address == 0x26964:
            events.append('close_audio_' + ('main' if m.reg_read(UC_ARM_REG_R1) == session + 0x2d0 else 'alt'))
            ret()
        elif address in (0x23850, 0x266e4, 0x26aa8, 0x26864):
            events.append({0x23850: 'log_session_end', 0x266e4: 'stop_screen_helper',
                           0x26aa8: 'close_event_helper', 0x26864: 'close_timing_helper'}[address])
            ret()
        elif address == 0x193c0:
            ret(m.reg_read(UC_ARM_REG_R0))
        elif address == 0x1a608:
            ret(0x7777)
        elif address == 0x1930c:
            events.append('async_screen_teardown')
            ret()
        elif address in (0x1ab18, 0x19da4, 0x192ac):
            events.append({0x1ab18: 'clock_finalize', 0x19da4: 'timer_cancel',
                           0x192ac: 'timer_release'}[address])
            ret()
        elif not 0x26b60 <= address < 0x26eb0:
            raise ValueError('Unexpected teardown execution %#x' % address)

    u.hook_add(UC_HOOK_CODE, hook)
    u.reg_write(UC_ARM_REG_C1_C0_2, 0xf << 20)
    u.reg_write(UC_ARM_REG_FPEXC, 0x40000000)
    for reg, value in ((UC_ARM_REG_R0, session), (UC_ARM_REG_R1, dictionary if stream_type else 0),
                       (UC_ARM_REG_R2, 0), (UC_ARM_REG_R3, done),
                       (UC_ARM_REG_SP, stack), (UC_ARM_REG_LR, stop)):
        u.reg_write(reg, value)
    u.emu_start(0x26b60, stop, count=10000, timeout=1000000)
    assert u.reg_read(UC_ARM_REG_PC) == stop
    full = stream_type is None
    assert bytes(u.mem_read(done, 1)) == bytes([int(full)])
    assert get(session + 0x4c) == (0 if full else 0x4444)
    assert get(session + 0x13d0) == (0 if full else 0x5555)
    assert get(global_var) == (0 if full else session)
    if full:
        assert events == ['platform_tearDownStreams', 'log_session_end', 'stop_screen_helper',
                          'close_audio_alt', 'close_audio_main', 'close_event_helper',
                          'close_timing_helper', 'clock_finalize', 'timer_cancel', 'timer_release']
    else:
        assert events == (['platform_tearDownStreams', 'stop_screen_helper', 'async_screen_teardown']
                          if stream_type == 110 else ['platform_tearDownStreams',
                          'close_audio_' + ('main' if stream_type == 100 else 'alt')])
    return {'stream_type': stream_type, 'done': full, 'events': events,
            'session_timer_retained': not full}


def event_client_failure(elf):
    """Real stock HTTPClient error cleanup and completion of pending messages."""
    from unicorn import Uc, UC_ARCH_ARM, UC_MODE_ARM, UC_HOOK_CODE
    from unicorn.arm_const import (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_SP,
                                  UC_ARM_REG_LR, UC_ARM_REG_PC)
    u = Uc(UC_ARCH_ARM, UC_MODE_ARM)
    u.mem_map(0, 0x100000)
    for va, offset, size in elf.segments:
        u.mem_write(va, elf.raw[offset:offset + size])
    u.mem_map(0x2000000, 0x40000)
    client, first, second, callback, stack, stop = (
        0x2000000, 0x2010000, 0x2020000, 0x2031000, 0x203d000, 0x203f000)

    def put(at, value):
        u.mem_write(at, struct.pack('<I', value))

    def get(at):
        return struct.unpack('<I', u.mem_read(at, 4))[0]

    put(client + 0x1c, 3)  # waiting for reply
    for offset in (0x20, 0x2c, 0x34, 0x3c):
        put(client + offset, offset)
    put(client + 0x40, first)
    put(first + 8, second)
    put(second + 8, 0)
    for message in (first, second):
        put(message + 0x9dec, callback)
    events, completions = [], []

    def ret():
        u.reg_write(UC_ARM_REG_R0, 0)
        u.reg_write(UC_ARM_REG_PC, u.reg_read(UC_ARM_REG_LR))

    def hook(m, address, size, data):
        if address in (0x1a704, 0x19da4, 0x192ac):
            events.append({0x1a704: 'async_connect_release', 0x19da4: 'source_cancel',
                           0x192ac: 'source_release'}[address])
            ret()
        elif address == callback:
            message = m.reg_read(UC_ARM_REG_R0)
            completions.append({'message': 'first' if message == first else 'second',
                                'status': get(message + 0x9dd0)})
            ret()
        elif address == 0x19558:
            ret()
        elif not any(a <= address < b for a, b in ((0x69894, 0x699d0), (0x69b50, 0x69ef8))):
            raise ValueError('Unexpected HTTPClient execution %#x' % address)

    u.hook_add(UC_HOOK_CODE, hook)
    for reg, value in ((UC_ARM_REG_R0, client), (UC_ARM_REG_R1, (-6722) & 0xffffffff),
                       (UC_ARM_REG_SP, stack), (UC_ARM_REG_LR, stop)):
        u.reg_write(reg, value)
    u.emu_start(0x698dc, stop, count=10000, timeout=1000000)
    assert u.reg_read(UC_ARM_REG_PC) == stop
    assert get(client + 0x1c) == 5 and get(client + 0x40) == 0
    assert completions == [{'message': 'first', 'status': (-6722) & 0xffffffff},
                           {'message': 'second', 'status': (-6722) & 0xffffffff}]
    # Running the failed client again neither connects nor resends anything.
    u.reg_write(UC_ARM_REG_R0, client)
    u.reg_write(UC_ARM_REG_SP, stack)
    u.reg_write(UC_ARM_REG_LR, stop)
    u.emu_start(0x69b50, stop, count=10000, timeout=1000000)
    assert u.reg_read(UC_ARM_REG_PC) == stop
    assert get(client + 0x1c) == 5 and len(completions) == 2
    return {'state': 5, 'queue_empty': True, 'events': events, 'completions': completions,
            'retry_on_next_run': False,
            'scope': 'error cleanup; synthetic error injection, not a proven event ACK timeout deadline'}


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('binary', type=Path)
    args = p.parse_args()
    report = inspect(args.binary)
    elf = SavedELF(args.binary, EXPECTED_SHA256)
    cases = {}
    for name, now, options, expires in (
            ('before_deadline', 30 * NS - 1, {}, False),
            ('exact_deadline', 30 * NS, {}, False),
            ('after_deadline', 30 * NS + 1, {}, True),
            ('rx_counter_progress', 45 * NS, {'rx': 1}, False),
            ('control_activity_progress', 45 * NS, {'activity': 1}, False),
            ('idle_after_last_progress', 75 * NS + 1,
             {'rx': 1, 'last_rx': 1, 'activity': 1, 'last_activity': 1, 'idle_since': 45 * NS}, True)):
        result = run(elf, now, **options)
        assert bool(result['events']) == expires
        if name in ('rx_counter_progress', 'control_activity_progress'):
            assert result['idle_since_ns'] == now
        cases[name] = result
    screens = [screen_decision(elf, now, 10 * NS) for now in (40 * NS, 40 * NS + 1)]
    audio = [audio_receive(elf, kind, short) for kind in (100, 101) for short in (False, True)]
    print(json.dumps({'sha256': elf.sha256, 'session_cases': cases, 'screen_cases': screens,
                      'audio_receive_cases': audio,
                      'control_counter_cases': [control_activity(elf, attached) for attached in (False, True)],
                      'teardown_cases': [teardown_scope(elf, kind) for kind in (None, 100, 101, 110)],
                      'event_client_failure': event_client_failure(elf),
                      'scope': 'real ARM decisions; synthetic clocks/objects; external calls stubbed; no HU'}, indent=2))
