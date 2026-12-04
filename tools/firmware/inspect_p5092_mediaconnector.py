#!/usr/bin/env python3
"""Verify P5092 mediaconnector evidence offline; never executes firmware."""
import argparse
import json
from pathlib import Path

# Support both direct execution and package imports from outside the checkout.
import sys
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.inspect_p5092_wireless_path import SavedELF


SHA256 = 'd46ef32cc817b48b8b22df5bf348f24ae0f87fa6bbbea440241d61afd534d8a7'


def inspect(path):
    elf = SavedELF(path, SHA256)
    strings = {0x12712c: '/dev/media-con-ctrl', 0x126220: 'carplaytest',
               0x125528: 'carplaytestcapchk', 0x125510: 'carplaytestroleswitch',
               0x12553c: 'get_capabilities', 0x125550: 'role_swap',
               0x124eb4: 'carplaytestnoreset', 0x124ec8: 'carplaytestreset',
               0x126204: 'device', 0x126d18: '%d'}
    for address, expected in strings.items():
        if elf.string(address) != expected:
            raise ValueError('Unexpected string at %#x' % address)
    table = bytes.fromhex(
        '01 00 c0 53 00 00 00 00 04 00 00 00 64 00 00 00 '
        '00 01 40 51 01 00 00 00 00 00 00 00 00 00 00 00')
    if elf.read(0x128db8, 32) != table:
        raise ValueError('Unexpected CarPlay test table')
    for address, expected in {0x116dac: 0xe1d330b8, 0x116e28: 0xe3180001,
                              0x116e30: 0x15c5309c, 0x117090: 0xe3570002,
                              0x117144: 0xe3a03001, 0x117148: 0xe5c6309c,
                              0x113b5c: 0xe5d8309c, 0x113b64: 0x0a000052,
                              0x113ba4: 0xe5d7306c, 0x113ba8: 0xe3530001,
                              0x113bb0: 0xe3530002, 0x113bb8: 0xe3530003,
                              0x113cc0: 0xe3580000, 0x113cc8: 0xe3590000,
                              0x113d00: 0xe12fff3c, 0x113d04: 0xe59f107c,
                              0x114ca0: 0xe5c6706c, 0x116864: 0xea000089,
                              0x11b5dc: 0xea000047, 0x128780: 0x10f3fc,
                              0x119b28: 0xe5c65019, 0x119b2c: 0xe5c6701a,
                              0x119a68: 0xe5c73014, 0x119c38: 0xe1d431d4}.items():
        if elf.word(address) != expected:
            raise ValueError('Unexpected instruction at %#x' % address)
    calls = {0x117080: 0x10c978, 0x1170d0: 0x116d38,
             0x116eec: 0x10c978, 0x10ca50: 0x102cc8, 0x10ca6c: 0x102dd0,
             0x11c62c: 0x11b7d8, 0x11bd18: 0x114c68,
             0x116a98: 0x113af8, 0x113cb8: 0x117014,
             0x113c7c: 0x119af4, 0x11b708: 0x1199e8,
             0x10f40c: 0x10f18c, 0x10f288: 0x102fbc,
             0x10f2ac: 0x102cb0, 0x10f2c4: 0x102fbc,
             0x119c5c: 0x11ecf8, 0x119c68: 0x11ea68}
    for address, target in calls.items():
        if elf.arm_bl_target(address) != target:
            raise ValueError('Unexpected call at %#x' % address)
    return {'sha256': elf.sha256, 'test_table_va': '0x128db8',
            'test_table_hex': table.hex(), 'capability_response_length': 4,
            'capability_mask': 1, 'calls': {hex(k): hex(v) for k, v in calls.items()},
            'scope': 'Static firmware checks only; no HU or wireless validation'}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('binary', type=Path)
    args = parser.parse_args()
    print(json.dumps(inspect(args.binary), indent=2))


if __name__ == '__main__':
    main()
