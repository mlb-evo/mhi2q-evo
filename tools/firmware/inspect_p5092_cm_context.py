#!/usr/bin/env python3
"""Hash-pinned CM/context checks; optional synthetic ARM registration roundtrip."""
import argparse
import json
from pathlib import Path
import struct
# Support both direct execution and package imports from outside the checkout.
import sys
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.inspect_p5092_wireless_integration import BT_STACK_HASH, expect_words
from tools.firmware.inspect_p5092_loader import OSAL, plt_import


def inspect(btstack, osal):
    b, o = SavedELF(btstack, BT_STACK_HASH), SavedELF(osal, OSAL)
    expect_words(b, {0x27a050: 0xe3a01001, 0x27a058: 0xe1a02001,
                     0x27a06c: 0xe5846004, 0x27a200: 0x1427c,
                     0x27a234: 0xe590e004, 0x27a2c0: 0xe590e004,
                     0x2424a4: 0xe3a00000, 0x2424a8: 0xe12fff1e,
                     0x243758: 0xe3a0207c, 0x24377c: 0xe5856008,
                     0x242c50: 0xe594305c, 0x242c6c: 0xe594400c})
    expect_words(o, {0x3f5fc: 0xe1a08001, 0x3f6a8: 0xe3580000,
                     0x3f6b0: 0x03a01003, 0x3f6b4: 0x13a01002})
    for site, target in {0x27a068: 0x1178e8, 0x27a13c: 0x117948,
                         0x27a2d4: 0x117120, 0x243718: 0x27a2ac,
                         0x243764: 0x1176cc, 0x2437ac: 0x1cca50,
                         0x2433e0: 0x27a2ac, 0x243414: 0x242778,
                         0x243428: 0x242bf4, 0x243430: 0x1ccaa0,
                         0x242c40: 0x2424a4}.items():
        if b.arm_bl_target(site) != target:
            raise ValueError('CM/context call changed: %#x' % site)
    if plt_import(o, o.arm_bl_target(0x3f6b8)) != 'pthread_mutexattr_settype':
        raise ValueError('Mutex attribute call changed')
    return b, {'btstack_sha256': b.sha256, 'osal_sha256': o.sha256,
               'mutex_type_argument': 2, 'handler_bytes': 124,
               'scope': 'Selected stock instructions; pthread behavior still needs live test'}


def emulate(elf):
    from unicorn import Uc, UC_ARCH_ARM, UC_MODE_ARM, UC_HOOK_CODE
    from unicorn import UC_PROT_READ, UC_PROT_WRITE, UC_PROT_EXEC
    from unicorn.arm_const import UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2
    from unicorn.arm_const import UC_ARM_REG_PC, UC_ARM_REG_LR, UC_ARM_REG_SP
    code = [(0x2436f4, 0x2437c0), (0x2433c8, 0x243440), (0x242778, 0x2427ec),
            (0x242bf4, 0x242c90), (0x2424a4, 0x2424ac), (0x1cca50, 0x1ccb00)]
    stubs = (0x27a2ac, 0x27a220, 0x1176cc)
    uc = Uc(UC_ARCH_ARM, UC_MODE_ARM)
    pages = set()
    for start, end in code + [(a, a+4) for a in stubs]:
        for page in range(start & ~4095, (end + 4095) & ~4095, 4096):
            if page not in pages:
                uc.mem_map(page, 4096, UC_PROT_READ | UC_PROT_EXEC); pages.add(page)
        uc.mem_write(start, elf.read(start, end-start))
    for address in (0x2c1000, 0x494000, 0x5000000, 0x6000000):
        uc.mem_map(address, 4096, UC_PROT_READ | UC_PROT_WRITE)
    uc.mem_map(0x7000000, 4096, UC_PROT_READ | UC_PROT_EXEC)
    head, own, other, stop = 0x494380, 0x5000100, 0x5000300, 0x7000000
    def put(a, *v): uc.mem_write(a, struct.pack('<' + 'I'*len(v), *v))
    def get(a): return struct.unpack('<I', uc.mem_read(a, 4))[0]
    put(0x2c18ec, 0x494370)
    put(head, other, other); put(other, head, head)
    depth, maximum = [0], [0]
    def instruction(machine, address, size, unused):
        if address == 0x27a2ac:
            depth[0] += 1; maximum[0] = max(maximum[0], depth[0])
        elif address == 0x27a220:
            depth[0] -= 1
            if depth[0] < 0: raise ValueError('Unbalanced stock unlock')
        elif address == 0x1176cc:
            dest, value, count = (machine.reg_read(r) for r in (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2))
            if dest != own or value != 0 or count != 124: raise ValueError('Unexpected memset')
            machine.mem_write(dest, b'\0'*count)
        elif any(a <= address and address+size <= z for a,z in code):
            return
        else:
            raise ValueError('Unexpected call outside local CM paths: %#x' % address)
        machine.reg_write(UC_ARM_REG_PC, machine.reg_read(UC_ARM_REG_LR))
    uc.hook_add(UC_HOOK_CODE, instruction)
    def call(address, r1=0):
        for reg, value in ((UC_ARM_REG_R0, own), (UC_ARM_REG_R1, r1),
                           (UC_ARM_REG_LR, stop), (UC_ARM_REG_SP, 0x6000800)):
            uc.reg_write(reg, value)
        uc.emu_start(address, stop, count=10000, timeout=1000000)
        if uc.reg_read(UC_ARM_REG_PC) != stop or depth[0]: raise ValueError('No balanced return')
        return uc.reg_read(UC_ARM_REG_R0)
    if call(0x2436f4, stop) != 0 or get(head+4) != own or get(own+0xc) != 0:
        raise ValueError('Registration mismatch')
    if call(0x2436f4, stop) != 5: raise ValueError('Duplicate registration accepted')
    if call(0x2433c8) != 0 or get(head) != other or get(head+4) != other or get(other) != head:
        raise ValueError('Deregistration did not restore list')
    if call(0x2433c8) != 13: raise ValueError('Repeated deregistration unexpectedly accepted')
    return {'stock_roundtrip': 'passed', 'duplicate_register_rc': 5, 'repeat_deregister_rc': 13,
            'maximum_nested_locks': maximum[0],
            'stubs': ['SDK lock/unlock counters', 'bounded memset'],
            'scope': 'Synthetic CM memory; no QNX, threads, radio or real mutex executed'}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('btstack', type=Path)
    parser.add_argument('libosal', type=Path)
    parser.add_argument('--emulate', action='store_true')
    args = parser.parse_args()
    elf, result = inspect(args.btstack, args.libosal)
    if args.emulate: result['emulation'] = emulate(elf)
    print(json.dumps(result, indent=2))
