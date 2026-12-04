#!/usr/bin/env python3
"""Verify the reviewed P5092 USB identity instruction sites in a saved ELF."""
import argparse
import json
from pathlib import Path

from inspect_p5092_wireless_path import SavedELF

SI_SHA256 = 'ac614c59f9b022b55151f2fef7983dca65631a2223830aa8ac83199305069239'
# Literal ARM words from the reviewed saved image. This is a static-site check,
# not execution of the MD5 implementation or a full dataflow verifier.
SITES = {
    0x16cf10: 0xe1cd10be,  # STRH vendor at sp+14
    0x16cf14: 0xe1cd20bc,  # STRH product at sp+12
    0x16cf24: 0xe28d100e,  # first update input
    0x16cf28: 0xe3a02002,  # two bytes
    0x16cf38: 0xe12fff33,
    0x16cf48: 0xe28d100c,  # second update input
    0x16cf54: 0xe12fff33,
    0x16cfd8: 0xe1a00007,  # serial length receiver
    0x16cfe4: 0xe1a0100a,  # UTF-8 pointer
    0x16cfec: 0xe1a02000,  # serial length
    0x16cff4: 0xe12fff33,
    0x17bf94: 0xe2841004,  # input serialNumber
    0x17bf98: 0xe59d005c,
    0x17bfb0: 0xebfe65e1,  # serial assignment
    0x183918: 0xe2811008,  # payload
    0x183920: 0xe281106c,  # defaultUniqueID
    0x183928: 0xebfe4687,  # DSI createString
}


def inspect(path):
    image = SavedELF(path, SI_SHA256)
    for address, instruction in SITES.items():
        if image.word(address) != instruction:
            raise ValueError('Unexpected instruction at %#x' % address)
    return {'sha256': image.sha256, 'checked_sites': len(SITES),
            'generator_va': '0x16cefc', 'dsi_publication_va': '0x183920',
            'reviewed_ascii_formula': 'MD5(LE16(vendor) + LE16(product) + serial)',
            'limitations': ['static sites only; ELF not executed',
                            'collision suffix policy not reproduced',
                            'wireless USB identifier equivalence requires live comparison']}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('smartphone_integrator', type=Path)
    args = parser.parse_args()
    print(json.dumps(inspect(args.smartphone_integrator), indent=2))


if __name__ == '__main__':
    main()
