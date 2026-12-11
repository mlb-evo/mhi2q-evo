"""Execute saved P5092 ID creation and URL argument forwarding; no HU access."""
import argparse
import json
from pathlib import Path
import struct

from tools.firmware.inspect_p5092_fileplayer_seek import inspect, MEDIA_SHA256
from tools.firmware.inspect_p5092_wireless_path import SavedELF


def emulate(path):
    # Gate instruction/table assumptions and the complete image identity first.
    inspect(path)
    from unicorn import Uc, UC_ARCH_ARM, UC_MODE_ARM, UC_HOOK_CODE
    from unicorn.arm_const import (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2,
                                   UC_ARM_REG_R5, UC_ARM_REG_R6, UC_ARM_REG_SP,
                                   UC_ARM_REG_PC, UC_ARM_REG_LR)
    elf = SavedELF(path, MEDIA_SHA256)
    results = []
    # Include a low-word carry and a high bit set; these are synthetic inputs.
    for previous in (0, 0xffffffff, 0x7fffffffffffffff):
        machine = Uc(UC_ARCH_ARM, UC_MODE_ARM)
        first = min(address for address, _, _ in elf.segments) & ~4095
        last = max(address + size for address, _, size in elf.segments)
        machine.mem_map(first, ((last + 4095) & ~4095) - first)
        for address, offset, size in elf.segments:
            machine.mem_write(address, elf.raw[offset:offset + size])
        pool = 0x5000000
        machine.mem_map(pool, 0x10000)
        state, context, player, wrapper, url, stack = (
            pool, pool + 0x1000, pool + 0x2000, pool + 0x4000,
            pool + 0x5000, pool + 0x8000)
        machine.mem_write(state + 12, struct.pack('<I', context))
        machine.mem_write(context + 12, struct.pack('<I', player))
        machine.mem_write(player + 0x588, struct.pack('<Q', previous))
        machine.mem_write(player + 0x590, struct.pack('<I', wrapper))
        observed = []

        def guard(uc, address, size, unused):
            if address == 0x160558:
                # Observe the real constructor's call ABI. Do not model Unicode,
                # allocation, reference counts or the URL object's lifetime.
                observed.append((uc.reg_read(UC_ARM_REG_R0), uc.reg_read(UC_ARM_REG_R1)))
                uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR))
            elif not (0x30435c <= address < 0x304394
                      or 0x304248 <= address < 0x30427c
                      or 0x263f00 <= address <= 0x263f30):
                raise ValueError('Unexpected producer dependency at %#x' % address)

        machine.hook_add(UC_HOOK_CODE, guard)
        machine.reg_write(UC_ARM_REG_R5, state)
        machine.reg_write(UC_ARM_REG_R6, url)
        machine.reg_write(UC_ARM_REG_SP, stack)
        machine.emu_start(0x30435c, 0x304394, count=32)
        if machine.reg_read(UC_ARM_REG_PC) != 0x304394:
            raise ValueError('ID increment did not reach the track boundary')
        expected = previous + 1
        if struct.unpack('<Q', machine.mem_read(player + 0x588, 8))[0] != expected:
            raise ValueError('Native 64-bit ID increment mismatch')
        machine.emu_start(0x304248, 0x30427c, count=128)
        descriptor = stack + 40
        if (machine.reg_read(UC_ARM_REG_PC) != 0x30427c
                or machine.reg_read(UC_ARM_REG_R0) != wrapper
                or machine.reg_read(UC_ARM_REG_R1) != descriptor
                or machine.reg_read(UC_ARM_REG_R2) != 1
                or struct.unpack('<Q', machine.mem_read(descriptor + 8, 8))[0] != expected
                or observed != [(descriptor + 16, url)]):
            raise ValueError('Native ID/URL descriptor submission mismatch')
        results.append({'previous_id': hex(previous), 'submitted_id': hex(expected),
                        'url_copy_argument': 'original URL object',
                        'destination': 'submitted descriptor +16'})
    return {'status': 'PASS', 'media_sha256': elf.sha256, 'vectors': results,
            'executed': 'saved ARM ID increment, descriptor constructor and submission argument setup',
            'intercepted': 'UnicodeString8 copy helper; arguments observed, helper not executed',
            'not_verified': 'live interception, request/session correlation, IPC, decoder or networking'}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('media', type=Path)
    print(json.dumps(emulate(parser.parse_args().media), indent=2))
