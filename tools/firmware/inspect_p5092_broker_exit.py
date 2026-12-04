#!/usr/bin/env python3
"""Pin and replay the P5092 brokerproxy CounterProbe exit hazard, offline only."""
import argparse
import json
from pathlib import Path
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.inspect_p5092_loader import plt_import
from tools.firmware.inspect_p5092_wireless_integration import expect_words
from tools.firmware.inspect_p5092_wireless_path import SavedELF

BROKER_HASH = '022a8cc9b794153f9f35c14a6503d400f947eb2aad87071812fafb7cc0fa804a'
PROBE_GLOBAL = 0xc61c
PROBE_DESTRUCTOR = 0x4adc
PROBE_USE = 0x5eac
PROBE_USE_END = 0x5ecc
FAULT_PC = 0x5ec4


def inspect(elf):
    expect_words(elf, {
        0x45f0: 0xe784c000,  # static probe initially null
        0x461c: 0xeafff4e5,  # register static destructor with __aeabi_atexit
        0x4ae4: 0xe5900000,  # destructor reads cached probe
        0x4af8: 0xe5903000,  # object's vtable
        0x4afc: 0xe5933004,  # deleting destructor slot
        0x4b00: 0xe12fff33,  # deletion through vtable
        0x4b04: 0xe5d43004,  # next operation is mutex teardown, no pointer clear
        0x4b30: 0xe1a00004,
        0x4b34: 0xe8bd8070,
        0x5e9c: 0xe794b006,  # worker obtains cached probe
        0x5eb4: 0xe59b3000,  # worker reads its vtable
        FAULT_PC: 0xe593301c,  # captured fault: load vtable+28
        0x5ec8: 0xe12fff33,
        0x6020: 0xebffee70,  # construct CounterProbe
        0x6024: 0xe784b006,  # cache it
    })
    got = (0x5c24 + elf.word(0x6060)) & 0xffffffff
    if got + elf.word(0x6088) != PROBE_GLOBAL:
        raise ValueError('Unexpected probe singleton')
    if (got + elf.word(0x462c)) & 0xffffffff != PROBE_DESTRUCTOR:
        raise ValueError('Unexpected registered destructor')
    if plt_import(elf, 0x19b8) != '__aeabi_atexit':
        raise ValueError('Unexpected static destructor registration')
    constructor = plt_import(elf, elf.arm_bl_target(0x6020))
    if constructor != '_ZN6probes12CounterProbeC1ERKN3ipl12basic_stringIcNS1_11char_traitsIcEENS1_9allocatorIcEEEEsbb':
        raise ValueError('Unexpected probe type')
    name = elf.string((got + elf.word(0x6084)) & 0xffffffff)
    if name != 'PROXY_comm_broker_Broker':
        raise ValueError('Unexpected probe name')
    return {'sha256': elf.sha256, 'object': 'probes::CounterProbe', 'name': name,
            'cached_pointer_va': hex(PROBE_GLOBAL), 'static_destructor_va': hex(PROBE_DESTRUCTOR),
            'fault_pc': hex(FAULT_PC), 'fault_operation': 'load probe vtable slot +28',
            'capture_cause': 'exit race is supported; no captured registers/core prove the freeing thread'}


def replay(elf, destroy):
    """Execute saved destructor/use with allocation/deletion at mock boundaries.

    The mock deleting destructor poisons the first word, as a freed/reused
    allocation can be. This establishes a possible interleaving, not a replay
    of the complete live process or proof of the captured freeing thread.
    """
    from unicorn import Uc, UcError, UC_ARCH_ARM, UC_MODE_ARM, UC_HOOK_CODE, UC_HOOK_MEM_INVALID
    from unicorn.arm_const import (UC_ARM_REG_R0, UC_ARM_REG_R3, UC_ARM_REG_R11,
                                   UC_ARM_REG_SP, UC_ARM_REG_LR, UC_ARM_REG_PC)
    machine = Uc(UC_ARCH_ARM, UC_MODE_ARM)
    machine.mem_map(0, 0x10000)
    for va, offset, size in elf.segments:
        machine.mem_write(va, elf.raw[offset:offset + size])
    machine.mem_map(0x5000000, 0x10000)
    obj, vtable, delete, call, stop = 0x5000000, 0x5001000, 0x5002000, 0x5002100, 0x5003000
    def word(address, value):
        machine.mem_write(address, struct.pack('<I', value))
    word(PROBE_GLOBAL, obj)
    word(obj, vtable)
    word(vtable + 4, delete)
    word(vtable + 28, call)
    events, faults = [], []
    def guard(uc, address, size, unused):
        if address == delete:
            events.append('delete')
            # Captured ref 0x7800004d minus the native load displacement 28.
            word(obj, 0x78000031)
            uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR))
        elif address == 0x4b04:
            # Mutex teardown is outside the cached pointer's lifetime boundary.
            uc.reg_write(UC_ARM_REG_PC, 0x4b30)
        elif address == call:
            events.append('probe_use')
            uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR))
    def fault(uc, access, address, size, value, unused):
        faults.append((uc.reg_read(UC_ARM_REG_PC), address))
        return False
    machine.hook_add(UC_HOOK_CODE, guard)
    machine.hook_add(UC_HOOK_MEM_INVALID, fault)
    machine.reg_write(UC_ARM_REG_SP, 0x500f000)
    if destroy:
        machine.reg_write(UC_ARM_REG_R0, PROBE_GLOBAL)
        machine.reg_write(UC_ARM_REG_LR, stop)
        machine.emu_start(PROBE_DESTRUCTOR, stop, count=50)
        if machine.reg_read(UC_ARM_REG_PC) != stop or events != ['delete']:
            raise ValueError('Destructor replay did not reach deletion')
        if struct.unpack('<I', machine.mem_read(PROBE_GLOBAL, 4))[0] != obj:
            raise ValueError('Expected cached pointer to survive deletion')
    machine.reg_write(UC_ARM_REG_R11, obj)
    machine.reg_write(UC_ARM_REG_LR, stop)
    try:
        machine.emu_start(PROBE_USE, PROBE_USE_END, count=30)
    except UcError:
        if not destroy or faults != [(FAULT_PC, 0x7800004d)]:
            raise
    if destroy:
        if faults != [(FAULT_PC, 0x7800004d)]:
            raise ValueError('Expected captured fault instruction/address')
    elif events != ['probe_use'] or faults:
        raise ValueError('Live probe use failed')
    return {'events': events, 'faults': [(hex(pc), hex(addr)) for pc, addr in faults]}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('library', type=Path)
    args = parser.parse_args()
    elf = SavedELF(args.library, BROKER_HASH)
    result = inspect(elf)
    result['live_probe'] = replay(elf, False)
    result['destroyed_probe'] = replay(elf, True)
    print(json.dumps(result, indent=2))


if __name__ == '__main__':
    main()
