#!/usr/bin/env python3
"""Emit support ABI code gates from pinned local SI/libutil, without HU access."""
import argparse
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from tools.firmware.inspect_p5092_si_context import SI_HASH
from tools.firmware.inspect_p5092_loader import UTIL
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.inspect_p5092_comm_runtime import DynamicELF

SI_RANGES = ((0x13a288, 0x13a350), (0x13a800, 0x13aa24),
             (0x1693b0, 0x169488), (0x16a348, 0x16a3e8),
             (0x158c14, 0x1594a4))
UTIL_SYMBOLS = ('_ZNK4util14UnicodeString84utf8Ev',
                '_ZN4util14UnicodeString89setStringEPKcNS_20UnicodeString_common8EncodingEjb',
                '_ZN4util9MD5EngineC1Ev', '_ZN4util9MD5EngineD1Ev',
                '_ZN4util9MD5Engine10updateImplEPKvj', '_ZN4util9MD5Engine6digestEv',
                '_ZN4util14UnicodeString8C1Ev')


def generate(si_path, util_path):
    si, util = SavedELF(si_path, SI_HASH), SavedELF(util_path, UTIL)
    dynamic = DynamicELF(util)
    symbols = [dynamic.symbol(name) for name in UTIL_SYMBOLS]
    out = ['/* Pinned SI %s; libutil %s. */' % (SI_HASH, UTIL)]
    for prefix, elf, ranges in (('si', si, SI_RANGES),
            ('util', util, [(s['value'], s['value'] + s['size']) for s in symbols])):
        for index, (begin, end) in enumerate(ranges):
            if prefix == 'util' and any(begin <= address < end for address in dynamic.relocations):
                raise ValueError('Runtime-relocated code cannot use raw byte gates')
            data = elf.read(begin, end - begin)
            out.append('static const unsigned char %s_support_%d[] = {' % (prefix, index))
            out.extend('    ' + ', '.join('0x%02x' % b for b in data[at:at + 16]) + ','
                       for at in range(0, len(data), 16))
            out.append('};')
        if prefix == 'si':
            out.append('static const struct { uintptr_t address; const unsigned char *bytes; size_t size; }')
            out.append('si_support_checks[] = {')
            out.extend('    {0x%xu, si_support_%d, sizeof(si_support_%d)},' %
                       (begin, i, i) for i, (begin, _) in enumerate(ranges))
        else:
            out.append('static const struct { const char *symbol; uintptr_t offset; const unsigned char *bytes; size_t size; }')
            out.append('util_support_checks[] = {')
            out.extend('    {"%s", 0x%xu, util_support_%d, sizeof(util_support_%d)},' %
                       (s['name'], s['value'], i, i) for i, s in enumerate(symbols))
        out.append('};')
    return '\n'.join(out) + '\n'


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('si', type=Path)
    parser.add_argument('util', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    args.output.write_text(generate(args.si, args.util))
