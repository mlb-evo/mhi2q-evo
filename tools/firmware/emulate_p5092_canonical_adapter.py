#!/usr/bin/env python3
"""Execute compiled canonical C and actual P5092 persisted-ID ARM offline.

No HU access or installed detours. Two saved call boundaries are redirected in
Unicorn. OS/string allocation/MD5 ABI are mocks; MD5 algorithm has its separate
real-libutil oracle. Queries, scoped resolver and stock persisted lookup execute.
"""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.emulate_p5092_si_manager import (
    Machine, GOT, MEMORY, OBJECT, EVENT, SHARED, REGISTRY, CATEGORY, EXECUTE)
from tools.firmware.inspect_p5092_si_context import SI_HASH
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.inspect_p5092_comm_runtime import DynamicELF

CANONICAL = b'7bbd5e395f6b8f44bfa4b7178061fd53'
SERIAL = b'A-bC012'


def case(si, adapter, wireless, name_flags):
    m = Machine(si)
    dynamic, stock = DynamicELF(adapter), DynamicELF(si)
    m.u.mem_map(0x1000000, 0x10000)
    for address, offset, size in adapter.segments:
        m.u.mem_write(address, adapter.raw[offset:offset + size])
    proxy, payload, record, pointers = OBJECT, EVENT, SHARED, REGISTRY
    row, row_pointers = MEMORY + 0x9000, REGISTRY + 0x100
    api, output, digest, digest_bytes = MEMORY + 0x8000, MEMORY + 0x8200, MEMORY + 0x8300, MEMORY + 0x8400
    allocation = MEMORY + 0xa000
    calls = []

    def string(at, raw):
        nonlocal allocation
        m.u.mem_write(at, bytes(0x28))
        m.u.mem_write(at + 6, b'\x01')
        m.put(at + 8, len(raw))
        ref, data = allocation, allocation + 4
        allocation += 0x100
        assert allocation < MEMORY + 0xc000
        m.put(at + 0xc, ref)
        m.put(ref, data)
        m.u.mem_write(data, raw + b'\0')

    def raw_string(at):
        size = m.get(at + 8)
        ref = m.get(at + 0xc)
        return bytes(m.u.mem_read(m.get(ref), size))

    def memset():
        destination, value, size, unused = m.args()
        m.u.mem_write(destination, bytes([value & 255]) * size)
        m.ret(destination)

    def memcpy():
        destination, source, size, unused = m.args()
        m.u.mem_write(destination, bytes(m.u.mem_read(source, size)))
        m.ret(destination)

    def memcmp():
        left, right, size, unused = m.args()
        m.ret(0 if bytes(m.u.mem_read(left, size)) == bytes(m.u.mem_read(right, size)) else 1)

    def memchr():
        address, byte, size, unused = m.args()
        raw = bytes(m.u.mem_read(address, size))
        index = raw.find(bytes([byte & 255]))
        m.ret(address + index if index >= 0 else 0)

    externals = {'pthread_self': lambda: m.ret(42),
                 'pthread_equal': lambda: m.ret(int(m.args()[0] == m.args()[1])),
                 'memset': memset, 'memcpy': memcpy, 'memcmp': memcmp, 'memchr': memchr,
                 'dlsym': lambda: (_ for _ in ()).throw(AssertionError('Unexpected dlsym'))}
    next_callback = EXECUTE + 0x100

    def callback(body):
        nonlocal next_callback
        address = next_callback
        next_callback += 4
        m.calls[address] = body
        return address

    for address in dynamic.relocations:
        m.put(address, dynamic.relocated_word(address))
    for offset in range(0, dynamic.tags.get(2, 0), 8):
        address, info = struct.unpack('<II', adapter.read(dynamic.tags[23] + offset, 8))
        assert info & 255 == 22
        symbol = dynamic.symbols[info >> 8]
        m.put(address, symbol['value'] if symbol['section'] else callback(externals[symbol['name']]))

    def copy_utf8():
        origin, destination, capacity, size_pointer = m.args()
        raw = raw_string(origin)
        if len(raw) > capacity:
            m.ret(0)
            return
        m.u.mem_write(destination, raw)
        m.put(size_pointer, len(raw))
        m.ret(1)

    def assign_address():
        destination, source, unused, unused2 = m.args()
        raw = bytes(m.u.mem_read(source, len(CANONICAL) + 1))
        assert destination == payload + 0x6c and raw == CANONICAL + b'\0'
        string(destination, CANONICAL)
        calls.append('compiled_serial_digest_assignment')
        m.ret()

    def md5_update():
        engine, source, size, unused = m.args()
        assert bytes(m.u.mem_read(source, size)) == SERIAL and size == len(SERIAL)
        calls.append('one_exact_serial_md5_update')
        m.ret()

    def find():
        owner, numeric_id, unused, unused2 = m.args()
        assert owner == proxy and numeric_id == 100
        m.ret(row)

    callbacks = (0x16a348, 0x1693b0, callback(lambda: m.ret()), callback(lambda: m.ret()),
                 callback(md5_update), callback(lambda: m.ret(digest)), callback(copy_utf8),
                 callback(assign_address), 0x16eee4, 0x16cefc, 0x168f18, callback(find))
    for i, address in enumerate(callbacks):
        m.put(api + i * 4, address)
    m.put(digest, 16)
    m.put(digest + 4, digest_bytes)
    m.put(digest + 8, 16)
    m.u.mem_write(digest_bytes, bytes.fromhex(CANONICAL.decode()))
    m.put(GOT + 0x6e4, CATEGORY)
    m.put(GOT + 0x540, CATEGORY)
    m.put(CATEGORY + 0x38, 100)
    for offset, expected in ((0xdc8, 0x20), (0xa4c, 0x40)):
        address = stock.relocated_word(GOT + offset)
        assert si.word(address) == expected
        m.put(GOT + offset, address)
    m.put(proxy + 0x410, 3)
    m.u.mem_write(proxy + 0x3f1, b'\x01')
    m.put(proxy + 8, 500)
    m.put(proxy + 0x220, 1)
    m.put(proxy + 0x224, 1)
    m.put(proxy + 0x228, pointers)
    m.put(pointers, record)
    m.put(record, 100)
    m.put(record + 0x2c, name_flags | 0x10)
    string(record + 4, CANONICAL)
    string(record + 0x30, b'Saved Phone')
    string(payload + 0x44, SERIAL)
    string(payload + 0x1c, b'Advertised Phone')
    m.u.mem_write(payload + 8, struct.pack('<HH', 0x05ac, 0x1234))
    m.put(payload + 0x14, 2 if wireless else 1)
    m.put(payload + 0x18, 2 if wireless else 0)
    m.put(proxy + 0x1b8, 1)
    m.put(proxy + 0x1bc, 1)
    m.put(proxy + 0x1c0, row_pointers)
    m.put(row_pointers, row)
    m.put(row, 100)
    m.put(row + 8 + 0x14, 1 if wireless else 2)
    m.put(row + 8 + 0x18, 2)
    string(row + 8 + 0x44, SERIAL)
    string(row + 8 + 0x6c, CANONICAL)
    persisted_before = bytes(m.u.mem_read(record, 0x58))
    m.put(output, 0xdeadbeef)

    def assign_name():
        destination, source, unused, unused2 = m.args()
        assert (destination, source) == (payload + 0x1c, record + 0x30)
        m.u.mem_write(destination, bytes(m.u.mem_read(source, 0x28)))
        calls.append('stock_saved_name_assignment')
        m.ret(destination)

    def trace_construct():
        m.put(m.args()[0] + 4, CATEGORY)
        m.ret()

    m.calls[0x156800] = trace_construct
    m.calls[0x156b4c] = lambda: m.ret()
    m.calls[0x156b88] = lambda: m.ret()
    m.calls[0x115598] = lambda: m.ret()
    m.calls[0x115cac] = lambda: m.ret()
    m.calls[0x115b8c] = memcmp
    m.calls[0x11573c] = assign_name
    # Only the reviewed lookup path runs; any fallback into stock hash/attached
    # is an assertion, not recursive interception that could hide a failure.
    def hash_boundary():
        assert m.u.reg_read(m.lr) == 0x16ef58
        m.u.reg_write(m.pc, dynamic.symbol('si_oracle_hash')['value'])

    def attached_boundary():
        assert m.u.reg_read(m.lr) == 0x16f300
        m.u.reg_write(m.pc, dynamic.symbol('si_oracle_attached')['value'])

    m.calls[0x16cefc] = hash_boundary
    m.calls[0x168f18] = attached_boundary
    assert m.run(dynamic.symbol('si_oracle_resolve')['value'], api, proxy, payload, output) == 1
    assert m.get(output) == 100 and m.get(proxy + 8) == 500
    assert bytes(m.u.mem_read(record, 0x58)) == persisted_before
    assert raw_string(payload + 0x6c) == CANONICAL
    assert ('stock_saved_name_assignment' in calls) == bool(name_flags)
    assert calls.count('one_exact_serial_md5_update') == 1
    assert raw_string(payload + 0x1c) == (b'Saved Phone' if name_flags else b'Advertised Phone')
    return {'transport': 'wireless' if wireless else 'USB', 'saved_name_flags': name_flags,
            'numeric_id_reused': 100, 'persisted_flags_unchanged': True,
            'counter_unchanged': True, 'calls': calls}


def verify(si_path, adapter_path):
    si = SavedELF(si_path, SI_HASH)
    digest = hashlib.sha256(adapter_path.read_bytes()).hexdigest()
    adapter = SavedELF(adapter_path, digest)
    return {'si_sha256': SI_HASH, 'adapter_sha256': digest,
            'cases': [case(si, adapter, wireless, flags)
                      for wireless in (False, True) for flags in (0, 0x20, 0x40, 0x60)],
            'scope': 'Compiled QNX C, actual stock lookup and coding; explicit external mocks',
            'deployment_ready': False}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('smartphone_integrator', type=Path)
    parser.add_argument('adapter', type=Path)
    args = parser.parse_args()
    print(json.dumps(verify(args.smartphone_integrator, args.adapter), indent=2))
