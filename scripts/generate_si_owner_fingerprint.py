#!/usr/bin/env python3
"""Emit pinned native owner lifecycle/publication/vtable gates, locally only."""
import argparse
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from tools.firmware.inspect_p5092_si_context import SI_HASH
from tools.firmware.inspect_p5092_wireless_path import SavedELF

RANGES = ((0x165668, 0x1657cc), (0x1831e0, 0x18347c), (0x183f20, 0x183f34),
          (0x1c17b0, 0x1c1880), (0x1c1880, 0x1c1950), (0x1c15c8, 0x1c1678),
          (0x170fe0, 0x171174), (0x18842c, 0x18847c), (0x185510, 0x1855c8),
          (0x128c28, 0x128c68), (0x13dbe8, 0x13dc40), (0x13d5a0, 0x13d5c4),
          (0x13ef44, 0x13efd8), (0x12919c, 0x1294bc), (0x13d774, 0x13d7ac),
          (0x12dcbc, 0x12dcf0), (0x12c168, 0x12c19c), (0x1282f8, 0x12832c),
          (0x13e3e0, 0x13e430), (0x13edd4, 0x13ede0),
          (0x183f1c, 0x183f20), (0x185394, 0x1853d8), (0x170ce0, 0x170d0c))


def generate(source):
    elf = SavedELF(source, SI_HASH)
    out = ['/* Pinned SI %s. Original functions/tables before interception. */' % SI_HASH]
    for i, (begin, end) in enumerate(RANGES):
        data = elf.read(begin, end - begin)
        out.append('static const unsigned char si_owner_body_%d[] = {' % i)
        out.extend('    ' + ', '.join('0x%02x' % b for b in data[at:at + 16]) + ','
                   for at in range(0, len(data), 16))
        out.append('};')
    out.append('static const struct { uintptr_t address; const unsigned char *bytes; size_t size; }')
    out.append('si_owner_checks[] = {')
    out.extend('    {0x%xu, si_owner_body_%d, sizeof(si_owner_body_%d)},' %
               (begin, i, i) for i, (begin, _) in enumerate(RANGES))
    out.append('};')
    return '\n'.join(out) + '\n'


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('si', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    args.output.write_text(generate(args.si))
