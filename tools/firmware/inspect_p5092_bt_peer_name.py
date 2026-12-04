#!/usr/bin/env python3
"""Verify the saved P5092 cached Bluetooth Remote Name reader; no HU access."""
import argparse
import json
from pathlib import Path
import struct
import sys
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.inspect_p5092_wireless_integration import BT_STACK_HASH, expect_words
from tools.firmware.inspect_p5092_loader import plt_import


def inspect(path):
    elf = SavedELF(path, BT_STACK_HASH)
    expect_words(elf, {
        0x159440: 0xe5d53000,  # active slot
        0x159458: 0xe5950008,  # context, from slot+4
        0x159428: 0xe2855d13,  # stride part 0x4c0
        0x15942c: 0xe2855008,  # plus 8
        0x159438: 0xe3580005,  # slots 1..4
        0x1594b0: 0xe5d42013,  # low BD_ADDR byte
        0x159490: 0xe5d42018,  # high BD_ADDR byte
        0x1594a4: 0xe1a0b402,  # high byte << 8 (numeric bits 40..47)
        0x159560: 0xe59dc090,  # returned cache-base offset
        0x159564: 0xe30004c8,  # returned slot stride
        0x159570: 0xe0207190,  # cache slot address
        0x1599d8: 0xe3a020ff,  # copy at most 255 name bytes
        0x1599dc: 0xe283003b,  # cached Remote Name buffer
        0x1599f4: 0xe5c4c13a,  # explicit NUL at last buffer byte
        0x254f1c: 0xe2840f9b,  # client at context+0x26c
        0x254f38: 0xe5945280,  # SDK remote fallback
        0x24280c: 0x1594300c,  # CM client's record
        0x242810: 0x1593402c,  # SDK remote
        # Actual Remote Name request/completion, separate from the query cache.
        0x14e06c: 0xe284000c,  # command begins at token+0xc
        0x14e074: 0xea023de7,  # tail call ME_GetRemoteDeviceName
        0x1dd834: 0xe594301c,  # command completion callback required
        0x1dd894: 0xe2840020,  # command BD_ADDR for current remote lookup
        0x1dd898: 0xe5c43008,  # command operation discriminator
        0x1dd89c: 0xe3a0301e,  # completion event kind
        0x1dd8a0: 0xe5c4303c,  # command completion event storage
        0x15143c: 0xe5d53000,  # completion event type
        0x151440: 0xe353001e,  # Remote Name result
        0x151450: 0xe5d57001,  # completion status
        0x151484: 0xe5951008,  # event references completed command, not remote
        0x151498: 0xe5d13028,  # returned name byte count
        0x15149c: 0xe591102c,  # borrowed returned name pointer
        0x1d3444: 0xe595301c,  # invoke command's own callback
        0x1d3448: 0xe12fff33,
    })
    cache = (0x2c0a50 + elf.word(0x159880)) & 0xffffffff
    if cache != 0x2c8238 or (0x159398 + elf.word(0x159870)) & 0xffffffff != 0x2c0a50:
        raise ValueError('Unexpected cache base')
    for site, target in ((0x159464, 0x254f08), (0x254f20, 0x2427f0),
                         (0x159970, 0x159374)):
        if elf.arm_bl_target(site) != target:
            raise ValueError('Unexpected cache call: %#x' % site)
    if plt_import(elf, elf.arm_bl_target(0x1599e0)) != 'strncpy':
        raise ValueError('Unexpected cached-name copy')
    return elf, {'btstack_sha256': elf.sha256, 'cache_address': hex(cache),
                 'slots': 4, 'name_offset': '0x3b', 'name_max_bytes': 255,
                 'address_order': 'SDK little-endian numeric BD_ADDR',
                 'remote_name_request': {
                     'entry': '0x1dd818', 'command_address_offset': '0x20',
                     'callback_offset': '0x1c', 'event_kind': '0x1e',
                     'event_command_offset': '0x08',
                     'result_name_length_offset': '0x28',
                     'result_name_pointer_offset': '0x2c',
                     'scope': 'Verified stock request/callback instructions; result belongs to command, not remote',
                 },
                 'status': 'PASS', 'scope': 'Saved instructions; live cache availability needs HU validation'}


def emulate(elf):
    from unicorn import Uc, UC_ARCH_ARM, UC_MODE_ARM, UC_HOOK_CODE
    from unicorn.arm_const import UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_PC
    from unicorn.arm_const import UC_ARM_REG_LR, UC_ARM_REG_SP
    uc = Uc(UC_ARCH_ARM, UC_MODE_ARM)
    uc.mem_map(0x100000, 0x400000)
    for va, offset, size in elf.segments:
        uc.mem_write(va, elf.raw[offset:offset + size])
    uc.mem_map(0x6000000, 0x10000)
    def put(a, v):
        uc.mem_write(a, struct.pack('<I', v))
    # Skip optional logging, while executing the stock cache traversal and
    # exact numeric address comparison. SDK lookup/Unicode/logging are mocks.
    got = 0x2c0a50
    logger = 0x6000000
    logger_slot = (got + elf.word(0x15986c)) & 0xffffffff
    put(logger_slot, logger)
    uc.mem_write(logger + 0x38, struct.pack('<h', 32767))
    cache, remote = 0x2c8238, 0x6000100
    slot = cache + 2 * 0x4c8
    uc.mem_write(slot + 4, b'\x01')
    put(slot + 0xc, 0x6000200)
    uc.mem_write(remote + 0x13, bytes((6, 5, 4, 3, 2, 1)))
    stubs = {0x11715c, 0x117078, 0x117180, 0x116f28}
    stop = 0x600f000
    def hook(machine, address, size, unused):
        if address == stop:
            machine.emu_stop()
        elif address == 0x254f08:
            machine.reg_write(UC_ARM_REG_R0, remote)
            machine.reg_write(UC_ARM_REG_PC, machine.reg_read(UC_ARM_REG_LR))
        elif address in stubs:
            machine.reg_write(UC_ARM_REG_R0, 0)
            machine.reg_write(UC_ARM_REG_PC, machine.reg_read(UC_ARM_REG_LR))
        elif address == 0x116ea4:
            raise ValueError('Unexpected logging branch')
    uc.hook_add(UC_HOOK_CODE, hook)
    results = []
    for high, low, expected in ((0x0102, 0x03040506, slot), (0x0605, 0x04030201, 0)):
        uc.reg_write(UC_ARM_REG_R0, low)
        uc.reg_write(UC_ARM_REG_R1, high)
        uc.reg_write(UC_ARM_REG_SP, 0x600e000)
        uc.reg_write(UC_ARM_REG_LR, stop)
        uc.emu_start(0x159374, stop, count=20000)
        actual = uc.reg_read(UC_ARM_REG_R0)
        if actual != expected:
            raise ValueError('Stock cache address comparison failed: %#x != %#x' % (actual, expected))
        results.append({'input_numeric_mac': '%04x%08x' % (high, low), 'result': hex(actual)})
    return results


def emulate_request(elf):
    """Execute actual request admission; OS lock, SDK lookup/queue are mocks."""
    from unicorn import Uc, UC_ARCH_ARM, UC_MODE_ARM, UC_HOOK_CODE
    from unicorn.arm_const import UC_ARM_REG_R0, UC_ARM_REG_PC, UC_ARM_REG_LR, UC_ARM_REG_SP
    uc = Uc(UC_ARCH_ARM, UC_MODE_ARM)
    uc.mem_map(0x100000, 0x400000)
    for va, offset, size in elf.segments:
        uc.mem_write(va, elf.raw[offset:offset + size])
    uc.mem_map(0x6000000, 0x10000)
    command, remote, sdk, stop = 0x6000200, 0x6000300, 0x6001000, 0x600f000
    uc.mem_write(0x2c0a50 + 0x744, struct.pack('<I', sdk))
    uc.mem_write(sdk + 0x271, b'\x01')
    queued = []
    def hook(machine, address, size, unused):
        if address == stop:
            machine.emu_stop()
        elif address in (0x27a2ac, 0x27a220):
            machine.reg_write(UC_ARM_REG_PC, machine.reg_read(UC_ARM_REG_LR))
        elif address == 0x1d9cd0:
            assert machine.reg_read(UC_ARM_REG_R0) == command + 0x20
            assert bytes(machine.mem_read(command + 0x20, 6)) == bytes((6, 5, 4, 3, 2, 1))
            machine.reg_write(UC_ARM_REG_R0, remote)
            machine.reg_write(UC_ARM_REG_PC, machine.reg_read(UC_ARM_REG_LR))
        elif address in (0x1ccac4,):
            machine.reg_write(UC_ARM_REG_R0, 0)  # not already queued
            machine.reg_write(UC_ARM_REG_PC, machine.reg_read(UC_ARM_REG_LR))
        elif address == 0x1d34f4:
            assert machine.reg_read(UC_ARM_REG_R0) == command
            raw = bytes(machine.mem_read(command, 0x40))
            assert raw[8] == 0x11 and raw[0x3c] == 0x1e and raw[0x3d] == 1
            assert struct.unpack_from('<I', raw, 0x18)[0] == remote
            queued.append(True)
            machine.reg_write(UC_ARM_REG_PC, machine.reg_read(UC_ARM_REG_LR))
    uc.hook_add(UC_HOOK_CODE, hook)
    results = []
    for callback, expected in ((0, 1), (stop, 2)):
        raw = bytearray(0x40)
        struct.pack_into('<I', raw, 0x1c, callback)
        raw[0x20:0x26] = bytes((6, 5, 4, 3, 2, 1))
        uc.mem_write(command, bytes(raw))
        uc.reg_write(UC_ARM_REG_R0, command)
        uc.reg_write(UC_ARM_REG_SP, 0x600e000)
        uc.reg_write(UC_ARM_REG_LR, stop)
        uc.emu_start(0x1dd818, stop, count=10000)
        actual = uc.reg_read(UC_ARM_REG_R0)
        assert actual == expected, (actual, expected)
        results.append({'callback_present': bool(callback), 'submit_result': actual})
    assert len(queued) == 1
    return {'status': 'PASS', 'vectors': results,
            'scope': 'Actual ARM request/admission; OS locks, current remote lookup and enqueue mocked'}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('btstack', type=Path)
    parser.add_argument('--emulate', action='store_true')
    args = parser.parse_args()
    elf, report = inspect(args.btstack)
    if args.emulate:
        report['stock_lookup_vectors'] = emulate(elf)
        report['remote_name_request_emulation'] = emulate_request(elf)
    print(json.dumps(report, indent=2))
