#!/usr/bin/env python3
"""Execute compiled QNX interception installer and saved ARM prefixes offline.

Memory/protect/cache callbacks are mocks; this does not validate QNX mprotect
or CPU cache coherency on HU. All reviewed original ARM prefixes and compiled C
installer execute, including a changed-body rejection and register/flag/stack
comparison with the original entry. No HU connections.
"""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from scripts.generate_si_intercepts_fingerprint import RANGES
from tools.firmware.emulate_p5092_si_manager import Machine, MEMORY, STACK, OBJECT, EXECUTE, STOP
from tools.firmware.inspect_p5092_si_context import SI_HASH
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.inspect_p5092_comm_runtime import DynamicELF


ARM_TRAMPOLINE_BYTES = 8 * 4

def verify(si_path, oracle_path):
    from unicorn.arm_const import (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2,
        UC_ARM_REG_R3, UC_ARM_REG_R4, UC_ARM_REG_R5, UC_ARM_REG_R6,
        UC_ARM_REG_R7, UC_ARM_REG_R8, UC_ARM_REG_R9, UC_ARM_REG_R10,
        UC_ARM_REG_R11, UC_ARM_REG_R12, UC_ARM_REG_SP, UC_ARM_REG_LR, UC_ARM_REG_CPSR)
    si = SavedELF(si_path, SI_HASH)
    digest = hashlib.sha256(oracle_path.read_bytes()).hexdigest()
    elf = SavedELF(oracle_path, digest)
    dynamic = DynamicELF(elf)
    m = Machine(si)
    m.u.mem_map(0x1000000, 0x4000)
    for address, offset, size in elf.segments:
        m.u.mem_write(address, elf.raw[offset:offset + size])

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

    externals = {'memcpy': memcpy, 'memcmp': memcmp, 'memset': memset}
    for address in dynamic.relocations:
        m.put(address, dynamic.relocated_word(address))
    for at in range(0, dynamic.tags.get(2, 0), 8):
        slot, info = struct.unpack('<II', elf.read(dynamic.tags[23] + at, 8))
        assert info & 255 == 22
        symbol = dynamic.symbols[info >> 8]
        assert not symbol['section'] and symbol['name'] in externals
        target = EXECUTE + len(m.calls) * 4
        m.put(slot, target)
        m.calls[target] = externals[symbol['name']]
    events = []

    def read():
        ctx, address, dest, size = m.args()
        assert ctx == OBJECT
        m.u.mem_write(dest, bytes(m.u.mem_read(address, size)))
        m.ret(1)

    def write():
        ctx, address, source, size = m.args()
        assert ctx == OBJECT
        events.append(('write', address))
        m.u.mem_write(address, bytes(m.u.mem_read(source, size)))
        m.ret(1)

    def protect():
        ctx, address, size, writable = m.args()
        assert ctx == OBJECT and writable in (0, 1)
        events.append(('protect', address, writable))
        m.ret(1)

    def sync():
        assert m.args()[0] == OBJECT
        events.append(('sync', m.args()[1]))
        m.ret(1)

    # A separate fixture map keeps fingerprints/trampolines away from the
    # Machine stack as the reviewed entry set grows.
    fixture = MEMORY + 0x10000
    m.u.mem_map(fixture, 0x10000)
    ops, descriptors, expected = fixture, fixture + 0x100, fixture + 0x1000
    assert descriptors + len(RANGES) * 20 <= expected
    expected_end = expected + sum(end - begin for begin, end in RANGES)
    trampoline = (expected_end + 0xfff) & ~0xfff
    hook = trampoline + len(RANGES) * ARM_TRAMPOLINE_BYTES
    assert hook + len(RANGES) * 4 <= fixture + 0x10000
    for i, callback in enumerate((read, write, protect, sync)):
        target = EXECUTE + 0x100 + i * 4
        m.put(ops + i * 4, target)
        m.calls[target] = callback
    for i, (begin, end) in enumerate(RANGES):
        data = si.read(begin, end - begin)
        m.u.mem_write(expected, data)
        m.u.mem_write(descriptors + i * 20, struct.pack('<5I', begin, hook + i * 4,
            trampoline + i * ARM_TRAMPOLINE_BYTES, expected, len(data)))
        expected += len(data)
    install = dynamic.symbol('si_arm_intercepts_apply')['value']

    def install_all():
        m.u.reg_write(m.sp, STACK)
        m.u.reg_write(m.lr, STOP)
        for reg, value in zip(m.regs, (descriptors, len(RANGES), ops, OBJECT)):
            m.u.reg_write(reg, value)
        m.u.emu_start(install, STOP, count=400000)
        assert m.u.reg_read(m.pc) == STOP, hex(m.u.reg_read(m.pc))
        return m.u.reg_read(m.regs[0])
    # Changed instruction deep inside resolver: reject before any protection/write.
    m.u.mem_write(RANGES[1][0] + 0x200, b'\0\0\0\0')
    assert install_all() == 0 and not events
    m.u.mem_write(RANGES[1][0] + 0x200, si.read(RANGES[1][0] + 0x200, 4))
    # Every complete body includes its tail/literal pool, not only the prefix.
    for begin, end in RANGES:
        original = si.read(end - 4, 4)
        m.u.mem_write(end - 4, bytes([original[0] ^ 1]) + original[1:])
        assert install_all() == 0 and not events, hex(begin)
        m.u.mem_write(end - 4, original)
    assert install_all() == 1
    regs = (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3,
            UC_ARM_REG_R4, UC_ARM_REG_R5, UC_ARM_REG_R6, UC_ARM_REG_R7,
            UC_ARM_REG_R8, UC_ARM_REG_R9, UC_ARM_REG_R10, UC_ARM_REG_R11,
            UC_ARM_REG_R12, UC_ARM_REG_SP, UC_ARM_REG_LR)
    verified = []
    for i, (source, end) in enumerate(RANGES):
        assert bytes(m.u.mem_read(source, 8)) == struct.pack('<2I', 0xe51ff004, hook + i * 4)
        for argument in (0, 4):
            stock = Machine(si)
            states = []
            for machine, entry in ((stock, source), (m, trampoline + i * ARM_TRAMPOLINE_BYTES)):
                machine.u.reg_write(UC_ARM_REG_CPSR, 0xa0000010)
                for n, reg in enumerate(regs):
                    machine.u.reg_write(reg, 0x123000 + n * 4)
                machine.u.reg_write(UC_ARM_REG_R0, OBJECT)
                machine.u.reg_write(UC_ARM_REG_R1, OBJECT + 0x400)
                machine.u.reg_write(UC_ARM_REG_R2, argument)
                machine.u.reg_write(UC_ARM_REG_SP, STACK)
                machine.u.mem_write(STACK - 0x200, bytes(0x204))
                machine.put(STACK, 0xfeedcafe)  # Fifth stock MD5 argument stays on entry stack.
                machine.put(OBJECT + 0xfc, OBJECT + 0x108)
                machine.put(OBJECT + 0x1b8, 1)
                machine.u.emu_start(entry, source + 8, count=8)
                assert machine.u.reg_read(machine.pc) == source + 8
                states.append(([machine.u.reg_read(reg) for reg in regs],
                    machine.u.reg_read(UC_ARM_REG_CPSR),
                    bytes(machine.u.mem_read(STACK - 0x200, 0x204))))
            assert states[0] == states[1], hex(source)
        verified.append(hex(source))
    return {'si_sha256': SI_HASH, 'oracle_sha256': digest,
            'compiled_install': 'PASS', 'full_body_rejection': 'PASS',
            'every_body_tail_or_literal_mismatch_rejected': True,
            'register_flags_stack_equivalence': verified,
            'qnx_memory_cache_syscalls': 'MOCKED; manual HU validation required'}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('si', type=Path)
    parser.add_argument('oracle', type=Path)
    parser.add_argument('--output', type=Path)
    args = parser.parse_args()
    report = verify(args.si, args.oracle)
    rendered = json.dumps(report, indent=2) + '\n'
    if args.output:
        args.output.write_text(rendered)
    print(rendered, end='')
