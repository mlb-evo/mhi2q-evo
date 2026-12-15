"""Join saved P5092 DSI dispatch/reply code with the compiled lookup adapter."""
import argparse
import hashlib
import json
from pathlib import Path
import struct

from tools.firmware.inspect_p5092_comm_runtime import DynamicELF
from tools.firmware.inspect_p5092_fileplayer_seek import inspect, MEDIA_SHA256
from tools.firmware.inspect_p5092_wireless_path import SavedELF


def emulate(media_path, oracle_path):
    from unicorn import Uc, UC_ARCH_ARM, UC_MODE_ARM, UC_HOOK_CODE
    from unicorn.arm_const import (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_SP,
                                   UC_ARM_REG_R2, UC_ARM_REG_R3, UC_ARM_REG_PC,
                                   UC_ARM_REG_LR, UC_ARM_REG_C1_C0_2, UC_ARM_REG_FPEXC)
    inspect(media_path)
    media = SavedELF(media_path, MEDIA_SHA256)
    oracle = SavedELF(oracle_path, hashlib.sha256(oracle_path.read_bytes()).hexdigest())
    dynamic = DynamicELF(oracle)
    machine = Uc(UC_ARCH_ARM, UC_MODE_ARM)
    oracle_base = 0x6000000

    def map_elf(elf, base):
        # Include BSS, unlike file-backed SavedELF.read().
        phoff = struct.unpack_from('<I', elf.raw, 28)[0]
        phsize, phcount = struct.unpack_from('<HH', elf.raw, 42)
        ends = []
        for i in range(phcount):
            kind, _, va, _, _, memsize, _, _ = struct.unpack_from(
                '<8I', elf.raw, phoff + i * phsize)
            if kind == 1:
                ends.append(va + memsize)
        first = min(address for address, _, _ in elf.segments) & ~4095
        last = (max(ends) + 4095) & ~4095
        machine.mem_map(base + first, last - first)
        for address, offset, size in elf.segments:
            machine.mem_write(base + address, elf.raw[offset:offset + size])
        return base + first, base + last

    map_elf(media, 0)
    oracle_first, oracle_last = map_elf(oracle, oracle_base)
    for address in dynamic.relocations:
        value = dynamic.relocated_word(address)
        machine.mem_write(oracle_base + address, struct.pack('<I', oracle_base + value))

    def symbol(name):
        return oracle_base + dynamic.symbol(name)['value']

    pool = 0x5000000
    machine.mem_map(pool, 0x10000)
    state, context, event, source, descriptor, wrapper, other_descriptor = (
        pool + 0x800, pool + 0x1000, pool + 0x1200, pool + 0x2000,
        pool + 0x3000, pool + 0x3500, pool + 0x3100)
    bus, array, records, listeners, reply_vtable, unknown_vtable = (
        pool + 0x4000, pool + 0x4100, pool + 0x4200, pool + 0x4300,
        pool + 0x4400, pool + 0x4800)
    stack, reply_callback, create_callback, drop_callback, stop = (
        pool + 0x8000, pool + 0xf000, pool + 0xf100, pool + 0xf104, pool + 0xff00)

    def put(address, *values):
        machine.mem_write(address, struct.pack('<' + 'I' * len(values), *values))

    def put_id(address, value):
        machine.mem_write(address, struct.pack('<Q', value))

    put(state, 0x6d3bf8)
    put(state + 12, context)
    put(context + 4, source + 0x80, bus, source)
    put(source + 0x300, state)
    put(source + 0x32c, 0)
    wrapper_handle = pool + 0x3600
    put(wrapper_handle + 4, wrapper)
    put(source + 0x590, wrapper_handle)
    put(bus + 8, 2)
    put(bus + 16, array)
    put(array, records, records + 8)
    put(records, 123, listeners, 456, listeners + 4)
    put(listeners, reply_vtable, reply_vtable)
    put(reply_vtable + 0x54, reply_callback)
    # Patch only emulated memory. No firmware file or on-unit vtable is changed.
    for vtable in (0x6d3bf8, 0x6d3a88, unknown_vtable):
        put(vtable + 0x64, symbol('fp_test_query'))
    observed, copies, drops, fences = [], [], [], []

    def guard(uc, address, size, unused):
        if address == create_callback:
            out, url = uc.reg_read(UC_ARM_REG_R0), uc.reg_read(UC_ARM_REG_R1)
            copies.append(url)
            put(out, url, url)
        elif address == drop_callback:
            value = uc.reg_read(UC_ARM_REG_R0)
            drops.append(struct.unpack('<II', uc.mem_read(value, 8)))
            put(value, 0, 0)
        elif address == pool + 0xf108:
            counter = struct.unpack('<Q', uc.mem_read(uc.reg_read(UC_ARM_REG_SP), 8))[0]
            fences.append((uc.reg_read(UC_ARM_REG_R0), uc.reg_read(UC_ARM_REG_R1),
                           uc.reg_read(UC_ARM_REG_R2) | uc.reg_read(UC_ARM_REG_R3) << 32,
                           counter))
        elif address == 0x22a2a0:
            if (uc.reg_read(UC_ARM_REG_R0) != source + 0x458
                    or uc.reg_read(UC_ARM_REG_R1) != 0):
                raise ValueError('Unexpected Initial-state string reset boundary')
        elif address == reply_callback:
            value = struct.unpack('<I', uc.mem_read(uc.reg_read(UC_ARM_REG_SP), 4))[0]
            observed.append((uc.reg_read(UC_ARM_REG_R0),
                             uc.reg_read(UC_ARM_REG_R2) | uc.reg_read(UC_ARM_REG_R3) << 32,
                             struct.unpack('<II', uc.mem_read(value, 8))))
        elif (oracle_first <= address < oracle_last
              or 0x323e1c <= address <= 0x323e50
              or 0x3050cc <= address <= 0x3050dc
              or 0x3049c8 <= address <= 0x3049f0
              or 0x3329d8 <= address <= 0x332a58):
            return
        else:
            raise ValueError('Unexpected adapter dependency at %#x' % address)
        uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR))

    machine.hook_add(UC_HOOK_CODE, guard)
    machine.reg_write(UC_ARM_REG_C1_C0_2, 0xf << 20)
    machine.reg_write(UC_ARM_REG_FPEXC, 1 << 30)

    def call(address, arg0=0, arg1=0):
        for register, value in ((UC_ARM_REG_R0, arg0), (UC_ARM_REG_R1, arg1),
                                (UC_ARM_REG_SP, stack), (UC_ARM_REG_LR, stop)):
            machine.reg_write(register, value)
        machine.emu_start(address, stop, count=10000)
        if machine.reg_read(UC_ARM_REG_PC) != stop:
            raise ValueError('ARM adapter exceeded the execution bound')
        return machine.reg_read(UC_ARM_REG_R0)

    identity = 0x8000000100000007
    put_id(source + 0x578, identity)
    put_id(source + 0x588, identity)
    put_id(descriptor + 8, identity)
    if call(symbol('fp_test_capture'), wrapper, descriptor) != 1:
        raise ValueError('Native descriptor capture failed')
    cases = []

    # Independent private-extension vector: query before any track wrapper exists.
    put_id(source + 0x588, 0x100000007)
    put(source + 0x590, 0)
    put(event + 12, 123)
    put_id(event + 16, 0x4350465000000009)
    call(0x323e1c, source, event)
    if fences != [(bus, 123, 0x4350465000000009, 0x100000007)]:
        raise ValueError('Native counter fence did not echo the original request/client')
    cases.append('counter-fence-before-first-wrapper')
    put_id(source + 0x588, identity)
    call(0x323e1c, source, event)
    if len(fences) != 1:
        raise ValueError('Private namespace collision was admitted')
    cases.append('counter-fence-namespace-exhaustion')
    put(source + 0x590, wrapper_handle)

    def query(label, client=123, requested=identity, target=listeners, url=descriptor + 16):
        observed.clear()
        put(event + 12, client)
        put_id(event + 16, requested)
        call(0x323e1c, source, event)
        expected = [] if target is None else [(target, requested, (url, url))]
        if observed != expected:
            raise ValueError('Adapter reply mismatch for %s: %r' % (label, observed))
        cases.append(label)

    query('current-entry')
    query('second-client', client=456, target=listeners + 4)
    query('unknown-client', client=789, target=None)
    query('stale-request', requested=identity - 1, target=None)
    put_id(source + 0x578, identity - 1)
    query('selected-ID-mismatch', target=None)
    put_id(source + 0x578, identity)
    put_id(source + 0x588, identity - 1)
    query('current-ID-mismatch', target=None)
    put_id(source + 0x588, identity)
    put(wrapper_handle + 4, wrapper + 4)
    query('foreign-wrapper', target=None)
    put(wrapper_handle + 4, wrapper)
    put(state, 0x6d3a88)
    query('paused-state')
    put(state, unknown_vtable)
    query('foreign-state', target=None)
    put(state, 0x6d3bf8)
    put(state + 12, 0)
    query('missing-context', target=None)
    put(state + 12, context)
    put_id(other_descriptor + 8, identity + 1)
    if call(symbol('fp_test_capture'), wrapper, other_descriptor) != 1:
        raise ValueError('Replacement capture failed')
    put_id(source + 0x578, identity + 1)
    put_id(source + 0x588, identity + 1)
    query('old-ID-after-replacement', target=None)
    query('replacement-entry', requested=identity + 1, url=other_descriptor + 16)
    put(other_descriptor, 1)
    if call(symbol('fp_test_capture'), wrapper, other_descriptor) != 0:
        raise ValueError('Unsupported descriptor accepted')
    query('unsupported-descriptor-retires-pair', requested=identity + 1, target=None)
    put(descriptor, 0)
    put_id(descriptor + 8, 1)
    put_id(source + 0x578, 1)
    put_id(source + 0x588, 1)
    call(symbol('fp_test_capture'), wrapper, descriptor)
    put_id(event + 16, 0x435046510000000a)
    call(0x323e1c, source, event)
    if fences[-1] != (bus, 123, 0x435046510000000a, 1):
        raise ValueError('Private ID snapshot did not preserve the request token')
    query('private-ticket-url', requested=0x435046520000000a)
    query('private-ticket-replay', requested=0x435046520000000a, target=None)
    put_id(event + 16, 0x435046510000000b)
    call(0x323e1c, source, event)
    call(0x3050cc, state)
    if (struct.unpack('<Q', machine.mem_read(source + 0x588, 8))[0] != 0
            or struct.unpack('<Q', machine.mem_read(source + 0x578, 8))[0] != 0xffffffffffffffff):
        raise ValueError('Saved Initial handler did not reset native ID/selection')
    cases.append('saved-Initial-handler-resets-counter-and-selection')
    put_id(source + 0x578, 1)
    put_id(source + 0x588, 1)
    call(symbol('fp_test_capture'), wrapper, descriptor)
    put_id(event + 16, 0x435046510000000c)
    call(0x323e1c, source, event)
    query('same-ID-new-ticket-rejects-old-owner', requested=0x435046520000000b, target=None)
    query('same-ID-new-ticket-url', requested=0x435046520000000c)
    call(symbol('fp_test_clear'))
    if copies != [descriptor + 16, other_descriptor + 16, descriptor + 16, descriptor + 16] or len(drops) != len(copies):
        raise ValueError('Native tuple string ownership mismatch')
    return {'status': 'PASS', 'media_sha256': media.sha256, 'oracle_sha256': oracle.sha256,
            'cases': cases,
            'executed': 'stock FQN dispatcher -> compiled QNX adapter/kernel -> stock reply multiplexer',
            'doubles': 'synthetic native objects, string create/drop and final DSI listener',
            'not_verified': 'live hook installation, synchronization, real string lifetime or Java delivery'}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('media', type=Path)
    parser.add_argument('oracle', type=Path)
    args = parser.parse_args()
    print(json.dumps(emulate(args.media, args.oracle), indent=2))
