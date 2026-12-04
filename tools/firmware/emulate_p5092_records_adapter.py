#!/usr/bin/env python3
"""Run the compiled QNX record adapter against pinned SI ARM in local Unicorn.

No HU access. External pthread/dlsym/memory and Unicode string assignment are
explicit mocks. Stock vector/add/copy/remove and the compiled adapter execute.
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


def verify(si_path, adapter_path):
    si = SavedELF(si_path, SI_HASH)
    adapter_hash = hashlib.sha256(adapter_path.read_bytes()).hexdigest()
    adapter = SavedELF(adapter_path, adapter_hash)
    dynamic = DynamicELF(adapter)
    m = Machine(si)
    m.u.mem_map(0x1000000, 0x3000)
    for address, offset, size in adapter.segments:
        m.u.mem_write(address, adapter.raw[offset:offset + size])
    thread = [42]
    copies = []

    def memset():
        destination, value, size, unused = m.args()
        m.u.mem_write(destination, bytes([value & 255]) * size)
        m.ret(destination)

    def memcmp():
        a, b, size, unused = m.args()
        m.ret(0 if bytes(m.u.mem_read(a, size)) == bytes(m.u.mem_read(b, size)) else 1)

    def memcpy():
        destination, source, size, unused = m.args()
        m.u.mem_write(destination, bytes(m.u.mem_read(source, size)))
        m.ret(destination)

    def dlsym():
        unused, name, unused2, unused3 = m.args()
        assert bytes(m.u.mem_read(name, 100)).split(b'\0')[0] == (
            b'_ZN10smartphone31CSmartphoneIntegratorController11s_pInstanceE')
        m.ret(0x1c5910)

    externals = {
        'pthread_self': lambda: m.ret(thread[0]),
        'pthread_equal': lambda: m.ret(int(m.args()[0] == m.args()[1])),
        'memset': memset, 'memcmp': memcmp, 'memcpy': memcpy, 'dlsym': dlsym,
    }
    for address in dynamic.relocations:
        try:
            m.put(address, dynamic.relocated_word(address))
        except ValueError as error:
            raise AssertionError('Unexpected adapter data relocation: %s' % error)
    # Bind all PLT imports, including the defined si_records_init function.
    for offset in range(0, dynamic.tags.get(2, 0), 8):
        address, info = struct.unpack('<II', adapter.read(dynamic.tags[23] + offset, 8))
        assert info & 255 == 22
        symbol = dynamic.symbols[info >> 8]
        if symbol['section']:
            m.put(address, symbol['value'])
        else:
            assert symbol['name'] in externals, symbol['name']
            target = EXECUTE + 0x100 + len(m.calls) * 4
            m.put(address, target)
            m.calls[target] = externals[symbol['name']]

    def assign_string():
        destination, source, unused, unused2 = m.args()
        copies.append((destination, source))
        m.u.mem_write(destination, bytes(m.u.mem_read(source, 0x28)))
        m.ret(destination)

    m.calls[0x11573c] = assign_string
    controller, proxy = OBJECT, OBJECT + 0x108
    store, payload = SHARED, SHARED + 0x200
    rows = [EVENT, EVENT + 0x200]
    m.put(0x1c5910, controller)
    m.put(GOT + 0x6e4, CATEGORY)
    m.put(CATEGORY + 0x38, 100)
    m.put(proxy + 0x1b8, 1)
    m.put(proxy + 0x1bc, 2)
    m.put(proxy + 0x1c0, REGISTRY)
    m.put(proxy + 0xe8, 0xffffffff)
    for i, row in enumerate(rows):
        m.put(REGISTRY + i * 4, row)
        m.put(row, 7 if not i else 0xffffffff)
    m.put(rows[0] + 8 + 0x14, 2)
    m.u.mem_write(payload, bytes(range(0xc8)))
    m.put(payload + 0x14, 2)
    bind = dynamic.symbol('si_p5092_records_bind')['value']
    upsert = dynamic.symbol('si_records_upsert')['value']
    withdraw = dynamic.symbol('si_records_withdraw')['value']
    prepare = dynamic.symbol('si_p5092_records_prepare')['value']
    bind_prepared = dynamic.symbol('si_p5092_records_bind_prepared')['value']
    prepared = SHARED + 0x100
    m.put(0x1c5910, 0)
    assert m.run(prepare, prepared) == 1
    assert m.run(bind_prepared, store, prepared) == 0
    m.put(0x1c5910, controller)
    assert m.run(bind, store) == 1
    # Constructor-prepared add API survives the live entry interception by
    # switching to an RX trampoline. The full old gate correctly rejects it.
    add_trampoline = EXECUTE + 0x700
    add_interceptor = EXECUTE + 0x710
    original_add = si.read(0x16ec80, 8)
    m.u.mem_write(add_trampoline, original_add + struct.pack('<2I', 0xe51ff004, 0x16ec88))
    m.u.mem_write(0x16ec80, struct.pack('<2I', 0xe51ff004, add_interceptor))

    def unexpected_interceptor():
        raise AssertionError('Prepared record adapter recursed through add interceptor')

    m.calls[add_interceptor] = unexpected_interceptor
    assert m.run(bind, store) == 0
    m.put(prepared + 4, add_trampoline)
    assert m.run(bind_prepared, store, prepared) == 1
    assert m.run(upsert, store, 7, payload, 0) == 1
    assert m.get(proxy + 0x1b8) == 1 and len(copies) == 4
    assert m.run(upsert, store, 8, payload, 0) == 1
    assert m.get(proxy + 0x1b8) == 2 and len(copies) == 8
    assert m.get(rows[1]) == 8
    assert m.run(withdraw, store, 8, 1) == 2
    assert m.get(proxy + 0x1b8) == 2 and len(copies) == 8
    thread[0] = 43
    assert m.run(upsert, store, 7, payload, 0) == 0
    assert m.run(withdraw, store, 8, 0) == 0
    assert len(copies) == 8
    thread[0] = 42
    assert m.run(withdraw, store, 8, 0) == 1
    assert m.get(proxy + 0x1b8) == 1 and len(copies) == 12
    assert m.get(rows[1]) == 0xffffffff
    m.put(rows[0] + 8 + 0x14, 1)
    assert m.run(withdraw, store, 7, 0) == 2
    assert m.get(proxy + 0x1b8) == 1
    m.u.mem_write(0x16ec80, original_add)
    assert m.run(bind, store) == 1
    # Change a body instruction outside the short entry-word gate.
    m.put(0x169900, si.word(0x169900) ^ 1)
    assert m.run(bind, store) == 0
    # Execute the compiled complete-dispatch wrapper around SI's real Creator,
    # including the internal event that runs after the custom drain event.
    creator, controller = MEMORY + 0xa000, MEMORY + 0xa200
    main_event, internal_event = EVENT + 0x400, EVENT + 0x500
    main_vtable, internal_vtable = MEMORY + 0x4000, MEMORY + 0x4100
    shared, tail = SHARED + 0x600, REGISTRY + 0x200
    boundary, api = SHARED + 0x800, SHARED + 0x900
    before_address, after_address = EXECUTE + 0x600, EXECUTE + 0x604
    main_address, tail_address, delete_address = EXECUTE + 0x608, EXECUTE + 0x60c, EXECUTE + 0x610
    order = []
    m.put(creator + 0xfc, controller)
    m.put(creator + 0x110, 1)
    m.put(creator + 0x114, tail)
    m.put(tail, internal_event)
    m.put(shared + 4, main_event)
    m.put(main_event, main_vtable)
    m.put(main_vtable + 8, main_address)
    m.put(internal_event, internal_vtable)
    m.put(internal_vtable + 8, tail_address)
    m.put(internal_vtable + 4, delete_address)
    m.put(api, 0x13e7a0)
    m.put(api + 4, before_address)
    m.put(api + 8, after_address)

    def before_dispatch():
        assert m.args()[0] == boundary
        assert m.get(creator + 0x110) == 1 and not m.get(creator + 0x108)
        order.append('compiled_boundary.before')
        m.ret()

    def after_dispatch():
        assert m.args()[:2] == (boundary, 17)
        assert not m.get(creator + 0x110) and not m.get(creator + 0x108)
        order.append('compiled_boundary.after')
        m.ret()

    def main_execute():
        assert m.args()[0] == main_event and m.get(creator + 0x108) == 1
        order.append('stock_main_event.execute')
        m.ret(17)

    def tail_execute():
        assert m.args()[0] == internal_event and m.get(creator + 0x108) == 1
        order.append('stock_internal_event.execute')
        m.ret(5)

    def tail_delete():
        assert m.args()[0] == internal_event
        order.append('stock_internal_event.delete')
        m.ret()

    m.calls.update({before_address: before_dispatch, after_address: after_dispatch,
                    main_address: main_execute, tail_address: tail_execute,
                    delete_address: tail_delete})
    assert m.run(dynamic.symbol('si_dispatch_init')['value'], boundary, creator, api, boundary) == 1
    assert m.run(dynamic.symbol('si_dispatch_call')['value'], boundary, creator, shared) == 17
    assert order == ['compiled_boundary.before', 'stock_main_event.execute',
                     'stock_internal_event.execute', 'stock_internal_event.delete',
                     'compiled_boundary.after']
    return {'si_sha256': SI_HASH, 'adapter_sha256': adapter_hash,
            'constructor_prepare_before_singleton': True,
            'prepared_add_trampoline_no_recursion': True,
            'existing_updated_without_add': True, 'new_record_added': True,
            'stock_string_assignments': len(copies),
            'stock_removed_allocation_recycled': True,
            'usb_owner_retained': True, 'wrong_thread_rejected': True,
            'body_fingerprint_change_rejected': True,
            'compiled_creator_boundary': order, 'deployment_ready': False}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('smartphone_integrator', type=Path)
    parser.add_argument('adapter', type=Path)
    args = parser.parse_args()
    print(json.dumps(verify(args.smartphone_integrator, args.adapter), indent=2))
