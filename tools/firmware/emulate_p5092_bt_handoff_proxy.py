#!/usr/bin/env python3
"""Execute the saved P5092 mode serializer with synthetic dependencies only.

This records calls into serializer primitives, not COMM wire bytes. The native
primitive encodings and broker/client lifecycle require the matching core libs.
No firmware process, socket, device, constructor or Bluetooth operation runs.
"""
import argparse
import json
from pathlib import Path
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.inspect_p5092_wireless_integration import expect_words
from tools.firmware.inspect_p5092_loader import plt_import

PROXY_HASH = 'cf1520b555b6506e2c792049bf0b0a6e601193a78164352ac8777ee97c1a683b'
UPDATE_MODE_METHOD = 8
MODE_NOTHING = 0
MODE_CARPLAY = 2
SERIALIZER_START = 0x9d30
SERIALIZER_END = 0xa008


def verify(elf):
    expect_words(elf, {
        0x9d44: 0xe1a06001,  # mode argument
        0x9d48: 0xe1a08002,  # shared array argument
        0x9da0: 0xe3a02008,  # wire method ID
        0x9da4: 0xe1cd22bc,  # method stored in call header
        0x9e78: 0xe5933030,  # mode scalar writer
        0x9e9c: 0xe593301c,  # array null-flag writer
        0x9f0c: 0xe5933034,  # array count writer
        0x9f54: 0xe591301c,  # element null-flag writer
        0x9f8c: 0xe288800c,  # 12-byte shared-pointer element stride
        0xbabc: 0xe3580008,  # paired decoder recognizes same method
        0xbee8: 0xe593302c,  # paired mode reader
        0xbff0: 0xe59cc000,  # implementation virtual slot 0
        0xbff4: 0xe12fff3c,
        0x12250: SERIALIZER_START,
    })
    for site, name in {
        0x9dd8: '_ZN4util20SharedPtrDefaultBaseC2EPvPFvS1_S1_ES1_',
        0x9fbc: '_ZN4util10serializer9serializeERNS0_17IStreamSerializerERKNS_14UnicodeString8E',
    }.items():
        if plt_import(elf, elf.arm_bl_target(site)) != name:
            raise ValueError('Unexpected serializer dependency at %#x' % site)


def trace(elf, mode, addresses, fail_at=None):
    """Run real ARM instructions; replace only mutex/ownership/serializer calls.

    Addresses are synthetic strings or None elements. addresses=None is a null
    shared array; [] is a present empty array. Do not supply captured phone data.
    """
    from unicorn import Uc, UC_ARCH_ARM, UC_MODE_ARM, UC_HOOK_CODE
    from unicorn.arm_const import UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2
    from unicorn.arm_const import UC_ARM_REG_LR, UC_ARM_REG_SP

    verify(elf)
    if mode not in (MODE_NOTHING, MODE_CARPLAY):
        raise ValueError('Only synthetic Carplay/Nothing scenarios are supported')
    if addresses is not None and len(addresses) > 2:
        raise ValueError('At most two synthetic elements')
    uc = Uc(UC_ARCH_ARM, UC_MODE_ARM)
    uc.mem_map(0, 0x14000)
    for va, offset, size in elf.segments:
        uc.mem_write(va, elf.raw[offset:offset + size])
    uc.mem_map(0x5000000, 0x10000)
    uc.mem_map(0x6000000, 0x10000)
    uc.mem_map(0x7000000, 0x1000)
    owner, serializer, vtable, array_ref, array, elements = (
        0x5000000, 0x5000100, 0x5000200, 0x5000300, 0x5000400, 0x5000500)
    stop = 0x7000000
    operations, header = [], {}
    strings = {}

    def put(address, *values):
        uc.mem_write(address, struct.pack('<' + 'I' * len(values), *values))

    def get(address):
        return struct.unpack('<I', uc.mem_read(address, 4))[0]

    put(owner + 8, serializer)
    put(owner + 0x20, serializer)
    put(serializer, vtable)
    callbacks = {0x10: 'begin', 0x14: 'reset', 0x18: 'finish',
                 0x1c: 'null_flag', 0x30: 'mode', 0x34: 'count'}
    virtual = {}
    for slot, name in callbacks.items():
        target = stop + 0x100 + slot
        put(vtable + slot, target)
        virtual[target] = name
    put(array_ref, 0 if addresses is None else 1,
        0 if addresses is None else array, 0)
    if addresses is not None:
        put(array, len(addresses), elements)
        for index, value in enumerate(addresses):
            target = 0x5001000 + index * 0x100
            if value is not None:
                strings[target] = value
            put(elements + index * 12, 0 if value is None else 1,
                0 if value is None else target, 0)

    imports = {0x21c0: 'lock', 0x2268: 'shared_ctor', 0x2358: 'string'}
    completed = [False]

    def hook(machine, address, size, unused):
        if address == SERIALIZER_END:
            completed[0] = True
            machine.emu_stop()
            return
        name = virtual.get(address) or imports.get(address)
        if name is None:
            if (SERIALIZER_START <= address <= SERIALIZER_END or
                    address in (0xa28c, 0xa290, 0xa294, 0xa298)):
                return
            raise ValueError('Unmodelled dependency/instruction at %#x' % address)
        r0, r1 = (machine.reg_read(r) for r in (UC_ARM_REG_R0, UC_ARM_REG_R1))
        result = 0
        if name == 'shared_ctor':
            # Header layout is witnessed here; primitive byte order is not.
            header['method'] = struct.unpack('<H', machine.mem_read(r1 + 0x10, 2))[0]
        elif name == 'begin':
            result = 1
        elif name == 'reset':
            machine.mem_write(serializer + 4, b'\0')
        elif name in ('mode', 'null_flag', 'count'):
            operations.append([name, r1])
        elif name == 'string':
            if r1 not in strings:
                raise ValueError('Unexpected string representation')
            operations.append(['string', strings[r1]])
        elif name == 'finish':
            operations.append(['finish'])
        if fail_at is not None and len(operations) == fail_at:
            machine.mem_write(serializer + 4, b'\1')
            if name == 'string':
                result = 1
        machine.reg_write(UC_ARM_REG_R0, result)
        from unicorn.arm_const import UC_ARM_REG_PC
        machine.reg_write(UC_ARM_REG_PC, machine.reg_read(UC_ARM_REG_LR))

    uc.hook_add(UC_HOOK_CODE, hook)
    uc.reg_write(UC_ARM_REG_R0, owner)
    uc.reg_write(UC_ARM_REG_R1, mode)
    uc.reg_write(UC_ARM_REG_R2, array_ref)
    uc.reg_write(UC_ARM_REG_SP, 0x600f000)
    uc.reg_write(UC_ARM_REG_LR, stop)
    uc.emu_start(SERIALIZER_START, stop, count=10000)
    if not completed[0]:
        raise ValueError('Serializer did not reach the bounded finish boundary')
    return {'method': header.get('method'), 'operations': operations,
            'serializer_failed': bool(uc.mem_read(serializer + 4, 1)[0]),
            'wire_bytes_verified': False, 'transport_or_bluetooth_executed': False}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('proxy', type=Path)
    args = parser.parse_args()
    elf = SavedELF(args.proxy, PROXY_HASH)
    result = {
        'sha256': elf.sha256,
        'disable': trace(elf, MODE_CARPLAY, ['02:00:00:00:00:01']),
        'restore': trace(elf, MODE_NOTHING, []),
        'null': trace(elf, MODE_CARPLAY, None),
        'two_elements': trace(elf, MODE_CARPLAY, ['02:00:00:00:00:01', None]),
        'mode_write_failure': trace(elf, MODE_CARPLAY, [], fail_at=1),
    }
    print(json.dumps(result, indent=2))


if __name__ == '__main__':
    main()
