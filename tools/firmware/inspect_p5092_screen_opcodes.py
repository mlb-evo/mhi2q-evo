#!/usr/bin/env python3
"""Hash-pinned screen opcode names/routes from saved P5092 ELF; no HU access."""
import argparse
import json
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.inspect_p5092_airplay import EXPECTED_SHA256
from tools.firmware.inspect_p5092_loader import plt_import
from tools.firmware.inspect_p5092_wireless_integration import expect_words
from tools.firmware.inspect_p5092_wireless_path import SavedELF


def branch_target(elf, address):
    word = elf.word(address)
    if word & 0xff000000 != 0xea000000:
        raise ValueError('Expected unconditional ARM B at %#x' % address)
    offset = word & 0xffffff
    if offset & 0x800000:
        offset -= 0x1000000
    return address + 8 + offset * 4


def inspect(path):
    elf = SavedELF(path, EXPECTED_SHA256)
    expect_words(elf, {
        0x29cec: 0xe59f3078, 0x29cf0: 0xe08f3003,
        0x29cf4: 0xe3500005, 0x29cf8: 0x908ff100,
        0x2b42c: 0xe3a01080, 0x2b444: 0xe590c014, 0x2b44c: 0xe12fff3c,
        0x2b458: 0xe5965048, 0x2b540: 0xe590c014, 0x2b544: 0xe12fff3c,
        0x2b58c: 0xe5d6304c, 0x2b590: 0xe3530005, 0x2b594: 0x908ff103,
        0x2b7f8: 0xe1a00007, 0x2b804: 0xe1cd04f0,
    })
    # printOpCode computes a PIC base, then selects these literal string offsets.
    base = 0x29cf0 + 8 + elf.word(0x29d6c)
    names = []
    literals = (0x29d78, 0x29d7c, 0x29d80, 0x29d84, 0x29d88, 0x29d70)
    name_routes = (0x29d30, 0x29d3c, 0x29d48, 0x29d54, 0x29d60, 0x29d18)
    for opcode, (literal, target) in enumerate(zip(literals, name_routes)):
        if branch_target(elf, 0x29d00 + opcode * 4) != target:
            raise ValueError('Unexpected printOpCode route')
        expect_words(elf, {target: 0xe59f0000 | (literal - target - 8),
                           target + 4: 0xe0830000, target + 8: 0xe12fff1e})
        names.append(elf.string((base + elf.word(literal)) & 0xffffffff))
    routes = [branch_target(elf, 0x2b59c + opcode * 4) for opcode in range(6)]
    if routes != [0x2b700, 0x2b908, 0x2b7f8, 0x2b80c, 0x2b7f8, 0x2b7f8]:
        raise ValueError('Unexpected ProcessFrames dispatch')
    for site, name in ((0x2b7fc, 'free'), (0x2b800, 'UpTicks'),
                       (0x2b7b0, 'AES_CTR_Update'), (0x2b7dc, 'ScreenStreamProcessData')):
        if plt_import(elf, elf.arm_bl_target(site)) != name:
            raise ValueError('Unexpected import at %#x' % site)
    if branch_target(elf, 0x2b808) != 0x2b310:
        raise ValueError('Unexpected continuation after discard')
    return {
        'sha256': elf.sha256,
        'opcodes': [{'kind': i, 'name': name, 'dispatch_va': hex(routes[i])}
                    for i, name in enumerate(names)],
        'kind5': 'full body read; free; refresh activity clock; continue',
        'kind5_calls_aes_or_decoder': False,
        'scope': 'saved stock AES path; wireless nonce requires independent evidence',
    }


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('binary', type=Path)
    args = parser.parse_args()
    print(json.dumps(inspect(args.binary), indent=2))
