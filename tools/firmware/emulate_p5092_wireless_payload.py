#!/usr/bin/env python3
"""Execute compiled QNX payload builder plus saved Unicode lifecycle ARM.

Only libc/heap, single-thread atomics and OS mutex primitives are mocked. All
Unicode constructors/setString/utf8/destructors and QNX builder execute. No HU.
"""
import argparse
import hashlib
import json
import math
from pathlib import Path
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.emulate_p5092_si_manager import Machine, MEMORY, OBJECT, EXECUTE, STACK, STOP
from tools.firmware.inspect_p5092_comm_runtime import DynamicELF
from tools.firmware.inspect_p5092_loader import UTIL, plt_import
from tools.firmware.inspect_p5092_wireless_path import SavedELF


def case(util, oracle, serial, name):
    native, compiled = DynamicELF(util), DynamicELF(oracle)
    m = Machine(util)
    m.u.mem_map(0x1000000, 0x10000)
    for address, offset, size in oracle.segments:
        m.u.mem_write(address, oracle.raw[offset:offset + size])
    allocations, freed, heap = set(), set(), [MEMORY + 0xb000]

    def allocate():
        size = m.args()[0]
        pointer = heap[0]
        heap[0] += (size + 15) // 16 * 16
        assert heap[0] < MEMORY + 0xf000
        allocations.add(pointer)
        m.u.mem_write(pointer, bytes(size))
        m.ret(pointer)

    def free():
        pointer = m.args()[0]
        if pointer:
            assert pointer in allocations and pointer not in freed
            freed.add(pointer)
        m.ret()

    def copy():
        dest, source, size, _ = m.args()
        m.u.mem_write(dest, bytes(m.u.mem_read(source, size)))
        m.ret(dest)

    def fill():
        dest, value, size, _ = m.args()
        m.u.mem_write(dest, bytes([value & 255]) * size)
        m.ret(dest)

    def memchr():
        pointer, value, size, _ = m.args()
        at = bytes(m.u.mem_read(pointer, size)).find(bytes([value & 255]))
        m.ret(0 if at < 0 else pointer + at)

    def atomic(sign):
        pointer, value, _, _ = m.args()
        old = m.get(pointer)
        m.put(pointer, (old + sign * value) & 0xffffffff)
        m.ret(old)

    def ceilf():
        value = struct.unpack('<f', struct.pack('<I', m.args()[0]))[0]
        m.ret(struct.unpack('<I', struct.pack('<f', math.ceil(value)))[0])

    external = {'malloc': allocate, '_ZnwjRKSt9nothrow_t': allocate, 'free': free,
                'memcpy': copy, 'memmove': copy, 'memset': fill, 'memchr': memchr,
                'ceilf': ceilf, 'atomic_add_value': lambda: atomic(1),
                'atomic_sub_value': lambda: atomic(-1),
                '_ZN4osal8MutexOps4initEP5_syncbbb': lambda: m.ret(),
                '_ZN4osal8MutexOps7destroyEP5_sync': lambda: m.ret(),
                'pthread_mutex_lock': lambda: m.ret(),
                'pthread_mutex_unlock': lambda: m.ret()}
    for address in native.relocations:
        try:
            m.put(address, native.relocated_word(address))
        except ValueError as error:
            if 'External relocation' not in str(error):
                raise
    for address in compiled.relocations:
        m.put(address, compiled.relocated_word(address))
    for offset in range(0, compiled.tags.get(2, 0), 8):
        slot, info = struct.unpack('<II', oracle.read(compiled.tags[23] + offset, 8))
        symbol = compiled.symbols[info >> 8]
        assert info & 255 == 22 and symbol['name'] in external
        target = EXECUTE + len(m.calls) * 4
        m.put(slot, target)
        m.calls[target] = external[symbol['name']]

    def redirect(value):
        m.u.reg_write(m.pc, value)

    def unknown(name):
        raise AssertionError('Unmocked libutil call: ' + name)

    for address in range(0x28000, 0x2b000, 4):
        if [util.word(address + at) & 0xfffff000 for at in (0, 4, 8)] != [
                0xe28fc000, 0xe28cc000, 0xe5bcf000]:
            continue
        name_ = plt_import(util, address)
        if name_ in external:
            m.calls[address] = external[name_]
        else:
            try:
                value = native.symbol(name_)['value']
                m.calls[address] = lambda value=value: redirect(value)
            except ValueError:
                m.calls[address] = lambda name_=name_: unknown(name_)
    api, session, temporary = MEMORY + 0x9000, MEMORY + 0x9100, MEMORY + 0xa000
    utf8 = native.symbol('_ZNK4util14UnicodeString84utf8Ev')['value']
    destroy = native.symbol('_ZN4util14UnicodeString8D1Ev')['value']
    setter = native.symbol('_ZN4util14UnicodeString89setStringEPKcNS_20UnicodeString_common8EncodingEjb')['value']
    construct = native.symbol('_ZN4util14UnicodeString8C1Ev')['value']
    m.u.mem_write(api, struct.pack('<11I', utf8, 0, destroy, setter, 0, 0, 0, 0, 0, 0, construct))
    m.u.mem_write(session, struct.pack('<3Q7I', 1, 1, 1, 1, 0, 0, 0, 0, len(serial), len(name)) +
                  serial.ljust(255, b'\0') + name.ljust(128, b'\0'))

    def run(name_, *args):
        m.u.reg_write(m.sp, STACK)
        m.u.reg_write(m.lr, STOP)
        for register, value in zip(m.regs, args):
            m.u.reg_write(register, value)
        m.u.emu_start(compiled.symbol(name_)['value'], STOP, count=100000)
        assert m.u.reg_read(m.pc) == STOP
        return m.u.reg_read(m.regs[0])

    assert run('si_wireless_payload_make', api, OBJECT, session) == 1
    assert (m.get(OBJECT + 0x14), m.get(OBJECT + 0x18), m.get(OBJECT + 0xbc)) == (2, 2, 0xffffffff)
    for offset, expected in ((0x1c, name), (0x44, serial), (0x6c, b''), (0x94, b'')):
        m.run(utf8, temporary, OBJECT + offset)
        size = m.get(temporary + 8)
        assert size == len(expected)
        if size:
            # Native reference-backed flag +6; inline storage starts at +0xc.
            inline = not bytes(m.u.mem_read(temporary + 6, 1))[0]
            raw = temporary + 0xc if inline else m.get(m.get(temporary + 0xc))
            actual = bytes(m.u.mem_read(raw, size + 1))
            assert actual == expected + b'\0', (offset, inline, actual, expected,
                bytes(m.u.mem_read(temporary, 40)).hex())
        m.run(destroy, temporary)
    run('si_wireless_payload_destroy', api, OBJECT)
    assert allocations == freed
    return {'serial_bytes': len(serial), 'name_bytes': len(name),
            'exact_native_roundtrip': True, 'native_allocations_released': len(freed)}


def verify(util_path, oracle_path):
    util = SavedELF(util_path, UTIL)
    digest = hashlib.sha256(oracle_path.read_bytes()).hexdigest()
    oracle = SavedELF(oracle_path, digest)
    vectors = ((b'ABC-serial-0123', b'Pavel'), (bytes(range(1, 256)), b''),
               ('serial-\u044f\U0001f4f1'.encode(), '\u0422\u0435\u043b\u0435\u0444\u043e\u043d \U0001f4f1'.encode()),
               (b'1', b'x' * 127))
    return {'util_sha256': UTIL, 'oracle_sha256': digest,
            'compiled_payload_native_unicode': [case(util, oracle, serial, name) for serial, name in vectors],
            'scope': 'OS/heap/atomics mocked; no phone interoperability claim'}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('util', type=Path)
    parser.add_argument('oracle', type=Path)
    parser.add_argument('--output', type=Path)
    args = parser.parse_args()
    rendered = json.dumps(verify(args.util, args.oracle), indent=2) + '\n'
    if args.output:
        args.output.write_text(rendered)
    print(rendered, end='')
