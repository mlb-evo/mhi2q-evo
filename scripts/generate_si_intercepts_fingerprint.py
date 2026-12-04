#!/usr/bin/env python3
"""Emit full P5092 interception-body gates from the pinned local image."""
import argparse
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from tools.firmware.inspect_p5092_si_context import SI_HASH
from tools.firmware.inspect_p5092_wireless_path import SavedELF

# Complete code + literal pools up to the next function. Same order as the C API.
RANGES = ((0x13e7a0, 0x13e860), (0x16eee4, 0x16f6c0),
          (0x16cefc, 0x16d084), (0x168f18, 0x168f7c),
          (0x16ec80, 0x16eee4), (0x165348, 0x165374),
          (0x165380, 0x1653b0), (0x165210, 0x16523c),
          (0x1651e0, 0x165208), (0x165244, 0x16526c),
          (0x165d04, 0x165d3c), (0x1660e4, 0x166194),
          (0x1663a0, 0x166460), (0x184a00, 0x184b60),
          (0x165668, 0x1657cc), (0x16625c, 0x166398),
          (0x169974, 0x169a40), (0x1651b0, 0x1651d8),
          (0x165274, 0x165298), (0x165328, 0x165348),
          (0x1652a0, 0x1652cc), (0x1652d4, 0x165300),
          (0x18acd4, 0x18ad18), (0x18aaf8, 0x18ac08),
          (0x18ac50, 0x18aca0), (0x1720f0, 0x172320),
          (0x17182c, 0x1718cc), (0x184b60, 0x184cac),
          (0x12d8f8, 0x12d930), (0x17cb48, 0x17d1c0), (0x17b958, 0x17c920), (0x183668, 0x183f1c))


def generate(source):
    elf = SavedELF(source, SI_HASH)
    out = ['/* Generated only from SHA256 %s. */' % SI_HASH]
    for index, (begin, end) in enumerate(RANGES):
        data = elf.read(begin, end - begin)
        out.append('static const unsigned char si_intercept_body_%d[] = {' % index)
        out.extend('    ' + ', '.join('0x%02x' % b for b in data[at:at + 16]) + ','
                   for at in range(0, len(data), 16))
        out.append('};')
    out.append('static const struct { uint32_t address; const unsigned char *bytes; size_t size; }')
    out.append('si_intercept_bodies[] = {')
    out.extend('    {0x%xu, si_intercept_body_%d, sizeof(si_intercept_body_%d)},' %
               (begin, i, i) for i, (begin, _) in enumerate(RANGES))
    out.append('};')
    return '\n'.join(out) + '\n'


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('elf', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    args.output.write_text(generate(args.elf))
