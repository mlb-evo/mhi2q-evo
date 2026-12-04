#!/usr/bin/env python3
"""Execute saved BT callback registration, forwarding thunk and slot enumeration.

Loader symbol resolution is modeled; this does not execute the QNX loader or a
live Bluetooth connection. No HU access.
"""
import argparse
from pathlib import Path
import struct
import sys
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.inspect_p5092_comm_runtime import DynamicELF
from scripts.prepare_bt_hook_host import BT_SHA, CALLBACK, CALLBACK_SLOT, prepare


def inspect(path):
    from unicorn import Uc, UC_ARCH_ARM, UC_MODE_ARM
    from unicorn.arm_const import UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R4
    from unicorn.arm_const import UC_ARM_REG_R5, UC_ARM_REG_SP, UC_ARM_REG_LR
    elf = SavedELF(path, BT_SHA)
    original = DynamicELF(elf)
    assert original.symbol(CALLBACK)['value'] == 0x12b9a0
    prepared = prepare(elf.raw)
    # The import must be undefined, with the same name/relocation; native text
    # and all other bytes are independently checked by bt_phone_host_test.py.
    uc = Uc(UC_ARCH_ARM, UC_MODE_ARM)
    uc.mem_map(0x100000, 0x400000)
    for va, offset, size in elf.segments:
        uc.mem_write(va, prepared[offset:offset + size])
    uc.mem_map(0x6000000, 0x10000)
    def put(a, v):
        uc.mem_write(a, struct.pack('<I', v))
    def get(a):
        return struct.unpack('<I', uc.mem_read(a, 4))[0]
    # Base-zero firmware relocations needed by the real enum body.
    for address, (kind, index) in original.relocations.items():
        symbol = original.symbols[index]
        if kind == 23:
            put(address, elf.word(address))
        elif symbol['section'] and kind in (2, 21):
            put(address, symbol['value'] + (elf.word(address) if kind == 2 else 0))
    hook = 0x600f000
    put(CALLBACK_SLOT, hook)  # Modeled LD_PRELOAD resolution of the import.
    obj = 0x6000000
    uc.reg_write(UC_ARM_REG_R4, obj)
    uc.reg_write(UC_ARM_REG_R5, 0x2c0a50)
    uc.reg_write(UC_ARM_REG_SP, 0x600e000)
    uc.emu_start(0x12c200, 0x12c21c, count=20)
    assert get(obj + 0x34) == hook
    # Native thunk recovers services from event->handler and preserves event.
    event, handler, services = obj + 0x100, obj + 0x200, obj + 0x300
    put(event + 4, handler)
    put(handler + 0x10, services)
    uc.reg_write(UC_ARM_REG_R0, event)
    uc.emu_start(0x12b9a0, 0x12a388, count=10)
    assert uc.reg_read(UC_ARM_REG_R0) == services
    assert uc.reg_read(UC_ARM_REG_R1) == event
    for index in range(5):
        uc.reg_write(UC_ARM_REG_R0, index)
        uc.reg_write(UC_ARM_REG_LR, hook)
        uc.emu_start(0x1d6404, hook, count=100)
        assert uc.reg_read(UC_ARM_REG_R0) == (0x2d5464 + index * 0x234 if index < 4 else 0)
    # Literal native enum table: number precedes the pointer to its name.
    for kind, label in ((4, 'LINK_CONNECT_IND'), (6, 'LINK_DISCONNECT'),
                        (7, 'LINK_CONNECT_CNF'), (11, 'AUTHENTICATED'),
                        (12, 'ENCRYPTION_CHANGE'), (101, 'HCI_INITIALIZED'),
                        (102, 'HCI_FATAL_ERROR'), (103, 'HCI_DEINITIALIZED')):
        found = False
        for at in range(0x2bb784, 0x2bb87c, 8):
            if elf.word(at) == kind:
                try:
                    found = label in elf.string(elf.word(at + 4))
                except ValueError:
                    pass
                if found:
                    break
        assert found, (kind, label)
    assert elf.word(0x2bbb04) == 22
    assert elf.string(elf.word(0x2bbb08)) == 'CONN_TERM_LOCAL_HOST'
    print('Saved BT ARM: callback import registration, original forwarding, four slots and event IDs PASS (loader modeled)')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('elf', type=Path)
    inspect(parser.parse_args().elf)
