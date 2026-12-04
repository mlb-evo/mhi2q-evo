#!/usr/bin/env python3
"""Generate the firmware fingerprint used by the btstack hook from the saved ELF."""
import argparse
import zlib
from pathlib import Path
import sys
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.inspect_p5092_wireless_integration import BT_STACK_HASH

SITES = (0x12b9a0, 0x12a388, 0x12c200, 0x12c210, 0x1d6404, 0x1d6418, 0x1dba6c, 0x203780, 0x203a70, 0x203ba0, 0x203ed0, 0x204490,
         0x277378, 0x277644, 0x277b98, 0x242790, 0x24280c,
         0x243758, 0x1d0de8, 0x1d0ecc, 0x1cff88,
         0x2433c8, 0x243410, 0x242bf4, 0x242c50, 0x2424a4,
         0x27a120, 0x27a134, 0x27a2ac, 0x27a220,
         0x1d0d88, 0x1d0e14, 0x1d0ee8, 0x1cff58, 0x1cff94,
         0x1d0050, 0x1d006c, 0x1d0248, 0x1cf948,
         0x202790, 0x2027c0, 0x2034b8, 0x203600, 0x203e4c,
         0x203ffc, 0x2772dc, 0x277468, 0x277578, 0x27762c,
         0x159440, 0x159458, 0x1594a4, 0x1594b0, 0x159530, 0x159560,
         0x1599d8, 0x1599f4, 0x254f1c, 0x254f38, 0x24280c,
         0x1dd818, 0x1dd834, 0x1dd890, 0x1dd8a0, 0x1d3358, 0x1d3438,
         0x15143c, 0x151484)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('elf', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    elf = SavedELF(args.elf, BT_STACK_HASH)
    rows = []
    for va in SITES:
        rows.append('    {0x%xu, {%s}}' %
                    (va, ','.join('0x%02x' % b for b in elf.read(va, 16))))
    args.output.write_text(
        '/* Generated from SHA256 %s. Selected code only, not a full hash. */\n' % BT_STACK_HASH +
        '#define BT_IMAGE_SIZE %du\n#define BT_IMAGE_CRC32 0x%08xu\n' %
        (len(elf.raw), zlib.crc32(elf.raw)) +
        'static const struct { uint32_t va; unsigned char bytes[16]; } checks[] = {\n' +
        ',\n'.join(rows) + '\n};\n')


if __name__ == '__main__':
    main()
