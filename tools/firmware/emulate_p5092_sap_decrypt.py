#!/usr/bin/env python3
"""Check saved P5092 SAP decrypt ABI in ARM with a mocked AES_CTR_Update.

No HU or real AES/SAP authentication; verifies state guards and ABI forwarding.
"""
import argparse
import json
from pathlib import Path
import sys
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.inspect_p5092_airplay import EXPECTED_SHA256
from tools.firmware.inspect_p5092_loader import plt_import

SAP_DECRYPT = 0x3c0f4
AES_UPDATE_PLT = 0x1b4a8
SAP_CTR_OFFSET = 0x24
SAP_READY_STATES = (4, 6)
MEMORY = 0x5000000
STOP = MEMORY + 0xf000


def verify(path):
    from unicorn import Uc, UC_ARCH_ARM, UC_MODE_ARM, UC_HOOK_CODE
    from unicorn.arm_const import UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3
    from unicorn.arm_const import UC_ARM_REG_SP, UC_ARM_REG_LR, UC_ARM_REG_PC
    elf = SavedELF(path, EXPECTED_SHA256)
    assert plt_import(elf, AES_UPDATE_PLT) == 'AES_CTR_Update'
    assert plt_import(elf, elf.arm_bl_target(0x2f978)) == 'APSMFiSAP_Decrypt'
    machine = Uc(UC_ARCH_ARM, UC_MODE_ARM)
    machine.mem_map(0, 0x100000)
    machine.mem_map(MEMORY, 0x10000)
    for va, offset, size in elf.segments:
        machine.mem_write(va, elf.raw[offset:offset + size])
    registers = (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3)
    sap, source, dest = MEMORY + 0x100, MEMORY + 0x200, MEMORY + 0x300
    calls = []

    def hook(uc, address, size, unused):
        if address != AES_UPDATE_PLT:
            return
        args = tuple(uc.reg_read(register) for register in registers)
        assert args == (sap + SAP_CTR_OFFSET, source, 16, dest)
        calls.append(args)
        # Synthetic operation only: checking pointer/length and output forwarding.
        data = bytes(uc.mem_read(source, args[2]))
        uc.mem_write(dest, bytes(value ^ 0xa5 for value in data))
        uc.reg_write(UC_ARM_REG_R0, 0)
        uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR))

    machine.hook_add(UC_HOOK_CODE, hook)
    machine.mem_write(source, bytes(range(16)))
    for state in SAP_READY_STATES + (0, 1, 5):
        machine.mem_write(sap, bytes([state]))
        before = len(calls)
        for register, value in zip(registers, (sap, source, 16, dest)):
            machine.reg_write(register, value)
        machine.reg_write(UC_ARM_REG_SP, MEMORY + 0xe000)
        machine.reg_write(UC_ARM_REG_LR, STOP)
        machine.emu_start(SAP_DECRYPT, STOP, count=1000)
        assert machine.reg_read(UC_ARM_REG_PC) == STOP
        if state in SAP_READY_STATES:
            assert machine.reg_read(UC_ARM_REG_R0) == 0 and len(calls) == before + 1
            assert bytes(machine.mem_read(dest, 16)) == bytes(value ^ 0xa5 for value in range(16))
        else:
            assert machine.reg_read(UC_ARM_REG_R0) != 0 and len(calls) == before
    return {'sha256': elf.sha256, 'abi': 'int Decrypt(sap, input, size, output)',
            'ready_states': list(SAP_READY_STATES), 'ctr_offset': hex(SAP_CTR_OFFSET),
            'state_guards': 'passed', 'forwarded_arguments': 'passed',
            'aes_ctr_update': 'mocked; no cryptographic verification', 'hu_access': 'none'}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('library', type=Path)
    args = parser.parse_args()
    print(json.dumps(verify(args.library), indent=2))
