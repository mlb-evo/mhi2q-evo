#!/usr/bin/env python3
"""Hash-pinned loader/config checks, including ELF files without section headers."""
import argparse
import json
from pathlib import Path
import struct

# Support both direct execution and package imports from outside the checkout.
import sys
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.inspect_p5092_wireless_integration import expect_words

OSAL = '7c867c29ef0b13209b1076f390c7fc82188017c43a36734c47317d0e9ecdc151'
UTIL = '45a4964721d4854a76054a6aae76685dbf354ad5082689e727a6ddeaab4079a8'


def plt_import(elf, address):
    """Decode this firmware's ARM PLT and resolve its DT_JMPREL symbol."""
    words = [elf.word(address + i) for i in (0, 4, 8)]
    if [w & 0xfffff000 for w in words] != [0xe28fc000, 0xe28cc000, 0xe5bcf000]:
        raise ValueError('Unexpected ARM PLT at %#x' % address)

    def immediate(word):
        value, rotate = word & 255, ((word >> 8) & 15) * 2
        return ((value >> rotate) | (value << (32 - rotate))) & 0xffffffff if rotate else value

    got = address + 8 + immediate(words[0]) + immediate(words[1]) + (words[2] & 4095)
    phoff = struct.unpack_from('<I', elf.raw, 28)[0]
    phsize, phcount = struct.unpack_from('<HH', elf.raw, 42)
    tags = {}
    for i in range(phcount):
        kind, offset, _, _, size, _, _, _ = struct.unpack_from('<8I', elf.raw, phoff + i * phsize)
        if kind == 2:
            for j in range(offset, offset + size, 8):
                tag, value = struct.unpack_from('<II', elf.raw, j)
                if not tag:
                    break
                tags[tag] = value
    if tags.get(20) != 17 or tags.get(11) != 16:  # REL, ELF32 symbol size
        raise ValueError('Unsupported dynamic tables')
    for offset in range(0, tags[2], 8):
        slot, info = struct.unpack('<II', elf.read(tags[23] + offset, 8))
        if slot == got:
            name = elf.word(tags[6] + (info >> 8) * 16)
            return elf.string(tags[5] + name)
    raise ValueError('No PLT relocation')


def inspect(root):
    osal = SavedELF(root / 'eso/lib/libosal.so', OSAL)
    util = SavedELF(root / 'eso/lib/libutil.so', UTIL)
    imports = [(osal, 0x51ff8, 'spawn'),
               (util, 0x2bfe8, '_ZN4osal11Environment11getVariableEPKc'),
               (util, 0x2c02c, '_ZN4osal11Environment11getVariableEPKc'),
               (util, 0x2c0c0, '_ZN4osal11Environment11getVariableEPKc'),
               (util, 0x2c4c0, '_ZN4osal11Environment11getVariableEPKc'),
               (util, 0x2c2ec, '_ZN4util6config8Provider8loadJSONEPKcj'),
               (util, 0x2c29c, '_ZN4util6config8Provider7loadBCFEPKc')]
    for elf, site, expected in imports:
        actual = plt_import(elf, elf.arm_bl_target(site))
        if actual != expected:
            raise ValueError('Unexpected import at %#x: %s' % (site, actual))
    constants = {0xd8e94: 'IPL_CONFIG_FILE_', 0xd8eb8: 'IPL_CONFIG_DIR_',
                 0xd8ec8: 'IPL_CONFIG_DIR', 0xd8edc: 'IPL_CONFIG_STRATEGY'}
    for address, expected in constants.items():
        if util.string(address) != expected:
            raise ValueError('Unexpected configuration key')
    expect_words(osal, {0x51fe8: 0xe3a01003, 0x51fec: 0x03a09000,
                        0x51ff0: 0xe58d9004, 0x51ff4: 0xe58dc000})
    return {'osal_sha256': osal.sha256, 'util_sha256': util.sha256,
            'process_start': 'ProcessTNG::startChild -> spawn',
            'environment': 'explicit vector when nonempty; null envp when empty',
            'provider_keys': list(constants.values()),
            'configuration_namespace': 'connectivity -> CONNECTIVITY suffix',
            'scope': 'Static call boundaries; effective environment/config and safe hook loading not proven'}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('root', type=Path)
    print(json.dumps(inspect(parser.parse_args().root), indent=2))
