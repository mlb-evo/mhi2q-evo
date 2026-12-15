"""Real compiled QNX callbacks against literal ARM32 native objects; no HU."""
from pathlib import Path
import hashlib
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.inspect_p5092_comm_runtime import DynamicELF
from unicorn import Uc, UC_ARCH_ARM, UC_MODE_ARM, UC_HOOK_CODE
from unicorn.arm_const import (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2,
                               UC_ARM_REG_R3, UC_ARM_REG_SP, UC_ARM_REG_LR, UC_ARM_REG_PC,
                               UC_ARM_REG_C1_C0_2, UC_ARM_REG_FPEXC)


def verify(path):
    image = SavedELF(path, hashlib.sha256(path.read_bytes()).hexdigest())
    dynamic = DynamicELF(image)
    base, stack, stop, imports, objects = 0x100000, 0x900000, 0xa00000, 0xb00000, 0xc00000
    u = Uc(UC_ARCH_ARM, UC_MODE_ARM)
    u.reg_write(UC_ARM_REG_C1_C0_2, 0xf << 20)
    u.reg_write(UC_ARM_REG_FPEXC, 1 << 30)
    u.mem_map(base, 0x600000)
    u.mem_map(stack - 0x100000, 0x100000)
    u.mem_map(stop, 0x1000)
    u.mem_map(imports, 0x10000)
    u.mem_map(objects, 0x10000)
    for address, offset, size in image.segments:
        u.mem_write(base + address, image.raw[offset:offset + size])
    names, addresses = {}, {}
    for symbol in dynamic.symbols:
        if not symbol['section'] and symbol['name']:
            target = imports + len(names) * 4
            names[target] = symbol['name']
            addresses[symbol['name']] = target

    def put(address, value):
        u.mem_write(address, struct.pack('<I', value & 0xffffffff))

    for address, (kind, index) in dynamic.relocations.items():
        value = image.word(address)
        if kind == 23:
            value += base
        elif kind in (2, 21):
            symbol = dynamic.symbols[index]
            target = base + symbol['value'] if symbol['section'] else addresses[symbol['name']]
            value = target + (value if kind == 2 else 0)
        else:
            raise AssertionError(('relocation', kind))
        put(base + address, value)
    for offset in range(0, dynamic.tags[2], 8):
        slot, info = struct.unpack('<II', image.read(dynamic.tags[23] + offset, 8))
        assert info & 255 == 22
        symbol = dynamic.symbols[info >> 8]
        put(base + slot, base + symbol['value'] if symbol['section'] else addresses[symbol['name']])
    uuid_ctor = imports + len(names) * 4
    names[uuid_ctor] = 'oracle_uuid_ctor'
    clock = 1234
    registers = (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3)

    def intercept(unused, pc, size, context):
        if pc not in names:
            return
        name = names[pc]
        args = [u.reg_read(reg) for reg in registers]
        result = 0
        if name in ('memcpy', 'memmove'):
            u.mem_write(args[0], bytes(u.mem_read(args[1], args[2])))
            result = args[0]
        elif name == 'memset':
            u.mem_write(args[0], bytes([args[1] & 255]) * args[2])
            result = args[0]
        elif name == 'memcmp':
            first, second = bytes(u.mem_read(args[0], args[2])), bytes(u.mem_read(args[1], args[2]))
            result = (first > second) - (first < second)
        elif name == 'calloc':
            assert args[0] == 1 and args[1] == 32
            result = objects + 0x4000
            u.mem_write(result, bytes(args[1]))
        elif name == 'airplay_clock_now_ms':
            result = clock
            u.reg_write(UC_ARM_REG_R1, 0)
        elif name == 'dlsym':
            assert bytes(u.mem_read(args[1], 32)).split(b'\0', 1)[0] == b'_ZN3ipl4UUIDC1Ejjjthhhhhh'
            result = uuid_ctor
        elif name not in ('pthread_mutex_lock', 'pthread_mutex_unlock', 'cp_log_printf',
                           'oracle_uuid_ctor'):
            raise AssertionError(('unreviewed external call', name))
        u.reg_write(UC_ARM_REG_R0, result & 0xffffffff)
        u.reg_write(UC_ARM_REG_PC, u.reg_read(UC_ARM_REG_LR))
    u.hook_add(UC_HOOK_CODE, intercept)

    def call(name, *args):
        for reg, arg in zip(registers, args):
            u.reg_write(reg, arg)
        u.reg_write(UC_ARM_REG_SP, stack - 16)
        u.reg_write(UC_ARM_REG_LR, stop)
        u.emu_start(base + dynamic.symbol(name)['value'], stop, count=1000000)
        assert u.reg_read(UC_ARM_REG_PC) == stop, name
        return u.reg_read(UC_ARM_REG_R0)

    def shared(pointer, at=objects):
        u.mem_write(at, struct.pack('<III', 1, pointer, 0))
        return at

    def apply(which, data, validity=1, boolean=0):
        pointer = objects + 0x100
        u.mem_write(pointer, data)
        call('vehicle_oracle_apply', which, shared(pointer), validity, boolean)

    def get(field):
        return call('vehicle_oracle_get', field)

    call('vehicle_oracle_reset')
    apply(0, struct.pack('<IIdI', 1, 0, 450.0, 0))
    apply(2, struct.pack('<IfI', 0, -0.6, 0))  # Unset temperature.state is valid.
    apply(5, bytes([1, 1, 0]))
    out = objects + 0x3000
    n = call('vehicle_oracle_status', out, 256)
    assert bytes(u.mem_read(out, n)) == bytes.fromhex(
        '40400017a1010006000301c200060004ffff0005000601')
    apply(0, struct.pack('<IIdI', 0, 0, 450.0, 0))
    apply(1, struct.pack('<III', 1, 100, 1))  # Fallback: 100 miles -> 161 km.
    n = call('vehicle_oracle_status', out, 256)
    assert bytes(u.mem_read(out + 10, 2)) == b'\x00\xa1'
    config = objects + 0x1000
    u.mem_write(config, struct.pack('<II', 6, 0))
    view = bytearray(0x3a8)
    struct.pack_into('<III', view, 0x39c, 1, config, 0)
    apply(3, bytes(view), validity=0x81)
    assert get(3) == 1 and get(4) == 1
    # Independent native HighFrequent object: two optional SharedPtr fields.
    real, display = objects + 0x1100, objects + 0x1200
    u.mem_write(real, struct.pack('<IfI', 1, 36.0, 0))
    u.mem_write(display, struct.pack('<IfI', 1, 72.0, 0))
    high = bytearray(0x90)
    struct.pack_into('<III', high, 0x2c, 1, display, 0)
    struct.pack_into('<III', high, 0x50, 1, real, 0)
    apply(4, bytes(high))
    assert get(0) == 1 and get(1) == 10000 and get(2) == 1234
    apply(4, bytes(high), validity=0)
    assert get(0) == 0
    call('vehicle_oracle_apply', 6, 0, 1, 1)
    call('vehicle_oracle_apply', 7, 0, 1, 1)
    assert get(5) == 1 and get(6) == 1
    # Reference-backed UnicodeString: actual common owned-copy code executes.
    sentence = b'$GPGGA,123519,4807.038,N,01131.000,E,1,08,0.9,545.4,M,46.9,M,,*47'
    raw, storage, string, element, vector = [objects + x for x in (0x2000, 0x2100, 0x2200, 0x2300, 0x2400)]
    u.mem_write(raw, sentence + b'\0')
    put(storage, raw)
    native_string = bytearray(40)
    native_string[6] = 1
    struct.pack_into('<II', native_string, 8, len(sentence), storage)
    u.mem_write(string, bytes(native_string))
    shared(string, element)
    u.mem_write(vector, struct.pack('<II', 1, element))
    call('vehicle_oracle_apply', 8, shared(vector), 0, 0)
    assert get(7) == 1 and get(8) == 1
    u.mem_write(raw, b'x' * len(sentence))
    n = call('vehicle_oracle_nmea', out, 256)
    assert bytes(u.mem_read(out, n)) == sentence
    # Numeric fix executes the production RMC parser on actual QNX ARM code,
    # through the same native Unicode/SharedPtr callback and acquisition clock.
    fix_valid, fix_latitude, fix_longitude, fix_course, fix_speed, fix_at = range(9, 15)
    sentence = b'$GPRMC,123519,A,4807.038,N,01131.000,E,022.4,084.4,230394,003.1,W*6A'
    u.mem_write(raw, sentence+b'\0')
    struct.pack_into('<II', native_string, 8, len(sentence), storage)
    u.mem_write(string, bytes(native_string))
    call('vehicle_oracle_apply', 8, shared(vector), 0, 0)
    assert get(fix_valid) == 1 and get(fix_latitude) == 481173000 and get(fix_longitude) == 115166667
    assert get(fix_course) == 84400 and get(fix_speed) == 11524 and get(fix_at) == 1234
    sentence = b'$GPRMC,123519,A,4807.038,N,01131.000,E,022.4,084.4,230394,,,E*78'
    u.mem_write(raw, sentence+b'\0')
    struct.pack_into('<II', native_string, 8, len(sentence), storage)
    u.mem_write(string, bytes(native_string))
    call('vehicle_oracle_apply', 8, shared(vector), 0, 0)
    assert get(fix_valid) == 1 and get(fix_latitude) == 481173000 and get(fix_longitude) == 115166667
    assert get(fix_course) == 84400 and get(fix_speed) == 11524 and get(fix_at) == 1234
    u.mem_write(raw, sentence[:-1]+b'0\0')  # Invalid checksum revokes the numeric fix.
    call('vehicle_oracle_apply', 8, shared(vector), 0, 0)
    assert get(fix_valid) == 0 and get(fix_at) == 0
    call('vehicle_oracle_rebind', 0)
    apply(0, struct.pack('<IIdI', 1, 0, 999.0, 0))  # Late old-epoch callback.
    assert get(3) == 0
    n = call('vehicle_oracle_status', out, 256)
    assert bytes(u.mem_read(out, n)) == bytes.fromhex('4040000ba1010005000601')
    # Stock mid-frequency object's gear is a 32-bit value at offset 0x1c.
    park_valid, parked, park_at = range(15, 18)
    gear_callback = 9
    park = bytes(0x1c) + struct.pack('<I', 1)
    drive = bytes(0x1c) + struct.pack('<I', 4)
    assert get(park_valid) == 0
    apply(gear_callback, park)
    assert get(park_valid) == 1 and get(parked) == 1 and get(park_at) == 1234
    clock = 2234
    apply(gear_callback, park)
    assert get(park_at) == 2234
    apply(gear_callback, drive)
    assert get(park_valid) == 1 and get(parked) == 0
    # Captured P5092 initial notification: valid + confirmation (0x81).
    apply(gear_callback, park, validity=0x81)
    assert get(park_valid) == 1 and get(parked) == 1 and get(park_at) == 2234
    apply(gear_callback, drive, validity=0x81)
    assert get(park_valid) == 1 and get(parked) == 0
    for validity in (0, 2, 3, 0x80, 0x82, 0x83, 0x101, -1):
        apply(gear_callback, park, validity=0x81)
        apply(gear_callback, park, validity=validity)
        assert get(park_valid) == 0 and get(parked) == 0 and get(park_at) == 0
    apply(gear_callback, park)
    call('vehicle_oracle_apply', gear_callback, shared(0), 1, 0)
    assert get(park_valid) == 0 and get(parked) == 0
    apply(gear_callback, park)
    call('vehicle_oracle_rebind', 2)
    apply(gear_callback, park)  # Late callback from the previous source epoch.
    assert get(park_valid) == 0 and get(parked) == 0 and get(park_at) == 0
    for kind, count in enumerate((4, 3, 2, 1)):
        for result in (0, 1):
            assert call('vehicle_oracle_notify', kind, result, result) == 110 + count
        assert call('vehicle_oracle_notify', kind, -1, -1) == 2
    # Speed stays subscribed. Park is retried on the second poll.
    assert call('vehicle_oracle_notify', 2, 0, -1) == 113
    call('vehicle_oracle_retry_setup')
    for clock in range(2000, 8000, 1000):
        assert call('vehicle_oracle_retry', 0) == 0
    clock = 7500
    assert call('vehicle_oracle_retry', 1) == 0  # Still inside retry delay.
    clock = 8000
    assert call('vehicle_oracle_retry', 1) == 100
    clock = 23000
    assert call('vehicle_oracle_retry', 0) == 101  # Timeout releases the reference.
    clock = 24000
    assert call('vehicle_oracle_retry', 1) == 201
    print('P5092 vehicle ARM callbacks: native scalar/SharedPtr layouts, source epochs, '
          'unit conversion, invalidation, owned NMEA copy, remote notification success and rebind PASS')


if __name__ == '__main__':
    verify(Path(sys.argv[1]))
