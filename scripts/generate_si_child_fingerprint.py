#!/usr/bin/env python3
"""Emit pinned native child launch/init/setup/stop/cleanup gates, locally only."""
import argparse
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from tools.firmware.inspect_p5092_si_context import SI_HASH
from tools.firmware.inspect_p5092_wireless_path import SavedELF

RANGES = ((0x184b60, 0x184cac), (0x18aedc, 0x18c188), (0x18adb0, 0x18aed8),
          (0x16a5f0, 0x16a700), (0x170e90, 0x170ec0),
          (0x17454c, 0x174654), (0x16e2dc, 0x16e6b4),
          (0x174acc, 0x174e70), (0x174828, 0x17490c),
          (0x185510, 0x1855c8), (0x1c1880, 0x1c1950),
          (0x166980, 0x166a28), (0x166a30, 0x166bb4),
          (0x1679cc, 0x167e8c), (0x167fbc, 0x168040),
          (0x148afc, 0x148b64), (0x1c0248, 0x1c0268),
          (0x17445c, 0x17454c),
          (0x17d3b4, 0x180040), (0x125f2c, 0x126080), (0x12629c, 0x126350))


def generate(source):
    elf = SavedELF(source, SI_HASH)
    out = ['/* Pinned SI %s. Original functions/tables before interception. */' % SI_HASH]
    for i, (begin, end) in enumerate(RANGES):
        data = elf.read(begin, end - begin)
        out.append('static const unsigned char si_child_body_%d[] = {' % i)
        out.extend('    ' + ', '.join('0x%02x' % b for b in data[at:at + 16]) + ','
                   for at in range(0, len(data), 16))
        out.append('};')
    out.append('static const struct { uintptr_t address; const unsigned char *bytes; size_t size; }')
    out.append('si_child_checks[] = {')
    out.extend('    {0x%xu, si_child_body_%d, sizeof(si_child_body_%d)},' %
               (begin, i, i) for i, (begin, _) in enumerate(RANGES))
    out.append('};')
    return '\n'.join(out) + '\n'


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('si', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    args.output.write_text(generate(args.si))
