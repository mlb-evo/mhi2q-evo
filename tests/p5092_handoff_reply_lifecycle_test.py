#!/usr/bin/env python3
"""Execute saved reply stub clientChange, including the captured bad target."""
from pathlib import Path
import struct
import sys
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.inspect_p5092_comm_runtime import DynamicELF
from tools.firmware.emulate_p5092_bt_handoff_proxy import PROXY_HASH
from unicorn import Uc, UC_ARCH_ARM, UC_MODE_ARM, UC_HOOK_CODE
from unicorn.arm_const import (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2,
                              UC_ARM_REG_LR, UC_ARM_REG_SP, UC_ARM_REG_PC)


def dispatch(elf, connected, client_id, old_layout=False):
    uc = Uc(UC_ARCH_ARM, UC_MODE_ARM)
    uc.mem_map(0, 0x14000)
    for va, offset, size in elf.segments:
        uc.mem_write(va, elf.raw[offset:offset + size])
    uc.mem_map(0x5000000, 0x10000)
    stub, implementation, table = 0x5000000, 0x5001000, 0x5002000
    stop, attach, detach = 0x5003000, 0x5004000, 0x5005000
    def put(address, value):
        uc.mem_write(address, struct.pack('<I', value))
    put(stub + 4, implementation)
    put(implementation, table)
    # Literal ARM offsets independent of the C header. Old slot 6 read the
    # next global startup_receiver, whose first word was 0x1457ec.
    put(table + 24, 0x1457ec if old_layout else attach)
    put(table + 28, detach)
    calls = []
    def guard(machine, address, size, unused):
        if address in (0xef1c, 0xef38):
            from unicorn.arm_const import UC_ARM_REG_R3
            target = machine.reg_read(UC_ARM_REG_R3)
            calls.append((target, machine.reg_read(UC_ARM_REG_R0),
                          machine.reg_read(UC_ARM_REG_R1)))
            machine.reg_write(UC_ARM_REG_PC, address + 4)
        elif not 0xeefc <= address < 0xef40:
            raise AssertionError('Unexpected native dependency: %#x' % address)
    uc.hook_add(UC_HOOK_CODE, guard)
    for reg, value in ((UC_ARM_REG_R0, stub), (UC_ARM_REG_R1, connected),
                       (UC_ARM_REG_R2, client_id), (UC_ARM_REG_LR, stop),
                       (UC_ARM_REG_SP, 0x500f000)):
        uc.reg_write(reg, value)
    uc.emu_start(0xeefc, stop, count=40)
    assert uc.reg_read(UC_ARM_REG_PC) == stop
    assert len(calls) == 1
    return calls[0]


def main():
    elf = SavedELF(Path(sys.argv[1]), PROXY_HASH)
    assert DynamicELF(elf).relocated_word(0x123dc) == 0xeefc
    for client_id in (0, 31000, 0xffffffff):
        assert dispatch(elf, 1, client_id) == (0x5004000, 0x5001000, client_id)
        assert dispatch(elf, 0, client_id) == (0x5005000, 0x5001000, client_id)
    assert dispatch(elf, 1, 31000, True)[0] == 0x1457ec
    print('Reply clientChange: ARM slots 6/7, this/client ID and captured bad target passed')


if __name__ == '__main__':
    main()
