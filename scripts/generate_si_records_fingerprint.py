#!/usr/bin/env python3
"""Generate complete stock record-function byte gates from pinned local P5092."""
import argparse
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from tools.firmware.inspect_p5092_si_context import SI_HASH
from tools.firmware.inspect_p5092_wireless_path import SavedELF

RANGES = ((0x16ec80, 0x16eee4), (0x1698c0, 0x169974), (0x169974, 0x169a40))


def generate(source):
    elf = SavedELF(source, SI_HASH)
    out = ['/* Generated from SHA256 %s. Stock record code only. */' % SI_HASH]
    for index, (begin, end) in enumerate(RANGES):
        data = elf.read(begin, end - begin)
        out.append('static const unsigned char si_records_code_%d[] = {' % index)
        out.extend('    ' + ', '.join('0x%02x' % b for b in data[at:at + 16]) + ','
                   for at in range(0, len(data), 16))
        out.append('};')
    out.append('static const struct { uintptr_t address; const unsigned char *bytes; size_t size; }')
    out.append('si_records_code_checks[] = {')
    out.extend('    {0x%xu, si_records_code_%d, sizeof(si_records_code_%d)},' %
               (begin, index, index) for index, (begin, end) in enumerate(RANGES))
    out.append('};')
    return '\n'.join(out) + '\n'


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('elf', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    args.output.write_text(generate(args.elf))
