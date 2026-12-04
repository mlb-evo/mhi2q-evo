"""Verify the saved P5092 NMEA formatter's mode selection, entirely offline.

Only the original compare/select/store instructions execute in Unicorn.
No provider, COMM connection, OS primitive or real position is simulated.
"""
import json
from pathlib import Path

from scripts.native_wireless_recovery import IMAGE
from tools.firmware.inspect_audi_connect_image import Image
from tools.firmware.inspect_p5092_wireless_path import SavedELF

ROOT = Path(__file__).resolve().parents[2]
SOURCE = 'eso/bin/apps/esoposprovider'
SOURCE_SHA256 = 'c40c5afb2ad248ad400ba4273dfeb65757fa526492ff08d840b06e0327c0d8d3'
SELECT_BEGIN, SELECT_END = 0x12e048, 0x12e05c
STACK, STACK_BYTES, MODE_SLOT = 0x200000, 0x1000, 0x50
GGA_ESTIMATED_QUALITY = 6
RMC_AUTONOMOUS_MODE, RMC_ESTIMATED_MODE = ord('A'), ord('E')


def inspect(elf):
    from unicorn import Uc, UC_ARCH_ARM, UC_MODE_ARM
    from unicorn.arm_const import UC_ARM_REG_R2, UC_ARM_REG_R8, UC_ARM_REG_SP

    # GGA receives r8 as quality. The following selector stores the mode;
    # RMC reloads that exact slot and passes it as its final %c argument.
    words = {
        0x12df00: 0xe08f5005, 0x12dfec: 0xe59f12c4,
        0x12e000: 0xe0851001, 0x12e004: 0xe58d801c,
        0x12e048: 0xe3580006, 0x12e04c: 0x03a08045,
        0x12e050: 0x13a08041, 0x12e058: 0xe58d8050,
        0x12e0dc: 0xe59f11dc, 0x12e0e0: 0xe59d9050,
        0x12e0ec: 0xe0851001, 0x12e108: 0xe58d9034,
        0x12e110: 0xebff7023,
    }
    for address, expected in words.items():
        if elf.word(address) != expected:
            raise ValueError('Formatter instruction changed at %#x' % address)
    base = 0x12df08 + elf.word(0x12e2b4)
    gga_format = elf.string((base + elf.word(0x12e2b8)) & 0xffffffff)
    rmc_format = elf.string((base + elf.word(0x12e2c0)) & 0xffffffff)
    if gga_format != 'GPGGA,%06u.%02u,%011.6f,%c,%012.6f,%c,%d,%02d,%01.1f,%.1f,M,,M,,':
        raise ValueError('GGA format changed')
    if rmc_format != 'GPRMC,%06u.%02u,A,%011.6f,%c,%012.6f,%c,%.1f,%.1f,%06u,,,%c':
        raise ValueError('RMC format changed')
    cases = []
    machine = Uc(UC_ARCH_ARM, UC_MODE_ARM)
    page = SELECT_BEGIN & ~0xfff
    machine.mem_map(page, 0x1000)
    machine.mem_write(page, elf.read(page, 0x1000))
    machine.mem_map(STACK, STACK_BYTES)
    for quality in range(256):
        machine.reg_write(UC_ARM_REG_SP, STACK)
        machine.reg_write(UC_ARM_REG_R8, quality)
        machine.reg_write(UC_ARM_REG_R2, 0)
        machine.emu_start(SELECT_BEGIN, SELECT_END, count=5)
        actual = int.from_bytes(machine.mem_read(STACK + MODE_SLOT, 4), 'little')
        expected = RMC_ESTIMATED_MODE if quality == GGA_ESTIMATED_QUALITY else RMC_AUTONOMOUS_MODE
        if actual != expected:
            raise ValueError('Unexpected mode for quality %d' % quality)
        if quality in (0, 1, 2, GGA_ESTIMATED_QUALITY):
            cases.append({'gga_quality': quality, 'rmc_mode': chr(actual)})
    return {'status': 'PASS', 'source_sha256': elf.sha256,
            'source': SOURCE, 'selector_cases': 256, 'examples': cases,
            'scope': 'Original ARM mode selector and pinned formatter arguments; no live fix or accuracy claim'}


def main():
    output = ROOT / 'build/rmc-mode-research'
    output.mkdir(parents=True, exist_ok=True)
    source = output / 'esoposprovider'
    image = Image(IMAGE)
    try:
        for path, inode in image.walk():
            if path == SOURCE:
                source.write_bytes(image.data(inode))
                break
        else:
            raise ValueError('Saved provider missing')
    finally:
        image.file.close()
    report = inspect(SavedELF(source, SOURCE_SHA256))
    text = json.dumps(report, indent=2) + '\n'
    (output / 'verification.json').write_text(text)
    print(text, end='')


if __name__ == '__main__':
    main()
