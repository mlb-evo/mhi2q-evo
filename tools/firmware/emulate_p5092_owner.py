#!/usr/bin/env python3
"""Execute the compiled QNX owner context preparation, binding and readiness.

The SI_CHILD backend uses this context. Only dlsym/libc and pthread queries are
mocks; saved SI bytes back the singleton, publisher and native state objects.
The former external-owner activation was removed on 2026-11-09. No HU access.
"""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.emulate_p5092_si_manager import Machine, MEMORY, OBJECT, EVENT, SHARED, REGISTRY, CATEGORY, EXECUTE, GOT, STACK, STOP
from tools.firmware.inspect_p5092_si_context import SI_HASH
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.inspect_p5092_comm_runtime import DynamicELF


def verify(si_path, oracle_path, lazy_running=False):
    si = SavedELF(si_path, SI_HASH)
    digest = hashlib.sha256(oracle_path.read_bytes()).hexdigest()
    elf = SavedELF(oracle_path, digest)
    dynamic = DynamicELF(elf)
    m = Machine(si)
    si_dynamic = DynamicELF(si)
    for address in si_dynamic.relocations:
        try:
            m.put(address, si_dynamic.relocated_word(address))
        except ValueError as error:
            if 'External relocation' not in str(error) and 'Unmapped address' not in str(error):
                raise
    m.u.mem_map(0x1000000, 0x10000)
    for address, offset, size in elf.segments:
        m.u.mem_write(address, elf.raw[offset:offset + size])
    thread = [42]

    def memcpy():
        dest, source, size, _ = m.args()
        m.u.mem_write(dest, bytes(m.u.mem_read(source, size)))
        m.ret(dest)

    def memcmp():
        a, b, size, _ = m.args()
        m.ret(int(bytes(m.u.mem_read(a, size)) != bytes(m.u.mem_read(b, size))))

    def memset():
        dest, value, size, _ = m.args()
        m.u.mem_write(dest, bytes([value & 255]) * size)
        m.ret(dest)

    def dlsym():
        _, name, unused, unused2 = m.args()
        assert bytes(m.u.mem_read(name, 100)).split(b'\0')[0] == b'_ZN10smartphone31CSmartphoneIntegratorController11s_pInstanceE'
        m.ret(0x1c5910)

    externals = {'memcpy': memcpy, 'memcmp': memcmp, 'memset': memset, 'dlsym': dlsym,
        'pthread_self': lambda: m.ret(thread[0]),
        'pthread_equal': lambda: m.ret(int(m.args()[0] == m.args()[1]))}
    for address in dynamic.relocations:
        m.put(address, dynamic.relocated_word(address))
    for at in range(0, dynamic.tags.get(2, 0), 8):
        slot, info = struct.unpack('<II', elf.read(dynamic.tags[23] + at, 8))
        assert info & 255 == 22
        symbol = dynamic.symbols[info >> 8]
        if symbol['section']:
            m.put(slot, symbol['value'])
        else:
            assert symbol['name'] in externals, symbol['name']
            target = EXECUTE + len(m.calls) * 4
            m.put(slot, target)
            m.calls[target] = externals[symbol['name']]

    def run(name, *args):
        m.u.reg_write(m.sp, STACK)
        m.u.reg_write(m.lr, STOP)
        for reg, value in zip(m.regs, args): m.u.reg_write(reg, value)
        m.u.emu_start(dynamic.symbol(name)['value'], STOP, count=100000)
        assert m.u.reg_read(m.pc) == STOP
        return m.u.reg_read(m.regs[0])

    controller, proxy = OBJECT, OBJECT + 0x108
    context, prepared = REGISTRY + 0x100, REGISTRY + 0x200
    initialized, running, publisher = EVENT, EVENT + 0x200, SHARED
    integration, table, row, rows = MEMORY + 0xb000, MEMORY + 0xb200, MEMORY + 0xa600, MEMORY + 0xa400
    m.put(GOT + 0x8b4, CATEGORY)
    m.put(GOT + 0xc78, CATEGORY)
    m.put(CATEGORY + 0x38, 100)
    m.put(GOT + 0xe34, 0x1c5910)
    m.put(0x1c5910, 0)
    assert run('si_p5092_owner_prepare', prepared) == 1
    m.put(0x1c5910, controller)
    m.put(controller + 0xcc4, publisher)
    m.put(publisher, 0x1c15d0)
    m.put(publisher + 4, 0x1c15fc)
    m.u.mem_write(publisher + 0xa8, b'\x01')
    m.u.mem_write(publisher + 0xb0, b'\x01')
    m.put(controller + 0x734, integration)
    m.put(integration, table)
    m.put(table + 0x24, EXECUTE + 0x200)
    m.put(controller + 0x11d0, 1)
    for index, state, vptr in ((1, initialized, 0x1c17b8), (2, running, 0x1c1888)):
        m.put(controller + 0x11d8 + index * 4, state)
        m.put(state, vptr)
        m.put(state + 0x20, index)
        m.put(state + 0x60, proxy)
    if lazy_running:
        # Initialized only: Running is created later by the native factory.
        m.put(controller + 0x11d8 + 2 * 4, 0)
    m.put(proxy + 0x1b8, 1)
    m.put(proxy + 0x1bc, 1)
    m.put(proxy + 0x1c0, rows)
    m.put(rows, row)
    m.put(row, 100)
    m.put(row + 8 + 0x14, 2)
    m.put(row + 8 + 0x18, 2)
    m.put(proxy + 0x4d8, 0xffffffff)
    m.put(proxy + 0x4dc, 0)
    m.put(proxy + 0x4e8, 0)
    m.put(proxy + 0x4f4, 0xffffffff)
    baseline = bytes(m.u.mem_read(proxy, 0x564))
    # A foreign publisher vtable refuses binding before the context is written.
    m.put(publisher, 0)
    assert run('si_p5092_owner_context_bind', context, prepared) == 0
    assert m.get(context) == 0
    m.put(publisher, 0x1c15d0)
    assert run('si_p5092_owner_context_bind', context, prepared) == 1
    assert m.get(context) == controller
    assert run('si_p5092_owner_ready', context) == 1
    # Outstanding stock process/dump cleanup must not be hidden by a new owner.
    # Exercise both the fallback payload and the app-ID keyed vector payload.
    for offset in (0x20, 0x24, 0x420, 0x424, 0x428, 0x42c):
        m.put(proxy + offset, 1)
        assert run('si_p5092_owner_ready', context) == 0
        m.put(proxy + offset, 0)
    app_rows, app_row = MEMORY + 0xb400, MEMORY + 0xb500
    m.put(proxy + 0x4c8, 1)
    m.put(proxy + 0x4cc, 1)
    m.put(proxy + 0x4d0, app_rows)
    m.put(app_rows, app_row)
    m.put(app_row, 0)  # CarPlay app ID.
    for offset in (8, 12, 16, 20):
        m.put(app_row + offset, 1)
        assert run('si_p5092_owner_ready', context) == 0
        m.put(app_row + offset, 0)
    m.put(proxy + 0x4c8, 0)
    m.put(proxy + 0x4cc, 0)
    m.put(proxy + 0x4d0, 0)
    # A busy native owner or started service is not idle.
    for offset, value in ((0x4d8, 0), (0x4f4, 0)):
        m.put(proxy + offset, value)
        assert run('si_p5092_owner_ready', context) == 0
        m.put(proxy + offset, 0xffffffff)
    m.u.mem_write(proxy + 0x563, b'\x01')
    assert run('si_p5092_owner_ready', context) == 0
    m.u.mem_write(proxy + 0x563, b'\x00')
    assert bytes(m.u.mem_read(proxy, 0x564)) == baseline
    assert run('si_p5092_owner_ready', context) == 1
    return {'si_sha256': SI_HASH, 'oracle_sha256': digest,
            'compiled_owner_context_bind': 'PASS',
            'foreign_publisher_refused': True,
            'outstanding_stock_process_and_dump_cleanup_rejected': True,
            'busy_owner_and_started_service_rejected': True,
            'initialized_without_running_ready': lazy_running}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('si', type=Path)
    parser.add_argument('oracle', type=Path)
    parser.add_argument('--output', type=Path)
    args = parser.parse_args()
    rendered = json.dumps([verify(args.si, args.oracle, lazy) for lazy in (False, True)], indent=2) + '\n'
    if args.output: args.output.write_text(rendered)
    print(rendered, end='')
