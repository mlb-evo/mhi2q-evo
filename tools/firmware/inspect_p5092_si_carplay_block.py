#!/usr/bin/env python3
"""Verify saved P5092 SI test/block boundaries; no execution or HU access."""
import argparse
import json
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.inspect_p5092_comm_runtime import DynamicELF
from tools.firmware.inspect_p5092_si_context import SI_HASH
from tools.firmware.inspect_p5092_wireless_path import SavedELF

SI_GOT = 0x1c21b8
CARPLAY_METHOD_MASK = 0x02
CARPLAY_BLOCK_GOT_OFFSET = 0x968
CARPLAY_BLOCK_MASK = 0x1000
CARPLAY_APP_ID = 0
GAL_APP_ID = 1
TEST_FAILED = 1
TEST_PASSED = 2
TEST_NO_DEVICE = 3

# Independent literal instruction anchors from the saved ARM disassembly.
# These verify selected boundaries, not all paths through the firmware.
WORDS = {
    0x17ec0c: 0xe3500000,  # VERIFIED lookup result
    0x17ec10: 0x1a000015,  # verified -> skip TestCarplay job
    0x17ec2c: 0xebfe9d5a,  # submit TestCarplay
    0x17ec74: 0xe59f30c4,  # CARPLAY_TEMPORARY_BLOCKED literal
    0x17ec88: 0xebffa805,  # lookup flag
    0x17ec98: 0x13c33002,  # clear CarPlay method if blocked
    0x17ed40: CARPLAY_BLOCK_GOT_OFFSET,
    0x17dc24: 0xebfffd87,  # match callback's 64-bit job ID
    0x17dca4: 0xe3520001,  # FAILED branch
    0x17dcac: 0xe3520003,  # NO_DEVICE branch
    0x17dd30: 0xe58d1018,  # failure path's local false flag
    0x17ddb8: 0xebfffdc4,  # remove completed job
    0x17d5cc: 0xe2400001,  # decrement pending count
    0x17d5d0: 0xe5840048,
    0x184388: 0xe3550001,  # handleDowntimeRetries only admits GAL
    0x184398: 0x0a000018,
    0x184410: 0xe3130b16,  # accepted state mask 0x5800
    0x184550: 0xe59f2070,  # generic CarPlay block arm
    0x18455c: 0xe3c11002,
    0x184518: 0xebff9207,  # set device flag
    0x1844b4: 0xebffb5ed,  # register downtime timer
    0x1845c8: CARPLAY_BLOCK_GOT_OFFSET,
    0x184d68: 0xebff904b,  # reset matching retry counter
    0x184dd4: 0xebff9004,  # clear temporary flag
    0x184f10: 0xebff8f63,  # read CarPlay block flag
    0x184f18: 0x13a0c002,  # restore CarPlay method iff flag was set
    0x184e80: 0xe180000c,
    0x184e94: 0xeafff9f3,  # publish device-list path, not TestCarplay
    0x18500c: CARPLAY_BLOCK_GOT_OFFSET,
    0x1c16c4: 0x184d4c,  # timer callback virtual slot
    0x187198: 0xebfff476,  # AppState path calls downtime handler
    0x183f20: 0xe5903060,  # active-app check
    0x183f24: 0xe59304d8,
    0x183f28: 0xe2900001,  # active app != -1; no transport arbitration
}


def inspect(path):
    elf = SavedELF(path, SI_HASH)
    for address, expected in WORDS.items():
        if elf.word(address) != expected:
            raise ValueError('Unexpected ARM word at %#x' % address)
    dynamic = DynamicELF(elf)
    flag_name = ('_ZN10smartphone27CTypesSmartphoneIntegration'
                 '37DEVICE_FLAG_CARPLAY_TEMPORARY_BLOCKEDE')
    slot = SI_GOT + CARPLAY_BLOCK_GOT_OFFSET
    kind, index = dynamic.relocations[slot]
    if kind != 21 or dynamic.symbols[index]['name'] != flag_name:
        raise ValueError('Unexpected CarPlay block relocation')
    flag_address = dynamic.relocated_word(slot)
    if elf.word(flag_address) != CARPLAY_BLOCK_MASK:
        raise ValueError('Unexpected CarPlay block mask')
    # Actual formatter strings bind numeric IDs to their meanings.
    names = {
        0x1b5838: 'handleDowntimeRetries',
        0x1b5e70: 'onEvent_downTimerExpired',
        0x1ace78: 'FAILED', 0x1a44e0: 'PASSED', 0x1a44e8: 'NO_DEVICE',
    }
    for address, expected in names.items():
        if elf.string(address) != expected:
            raise ValueError('Unexpected formatter/log string at %#x' % address)
    for literal, expected in ((0x172c88, 'CARPLAY'), (0x172c8c, 'GAL'),
                              (0x125434, 'FAILED'), (0x12543c, 'PASSED'),
                              (0x125438, 'NO_DEVICE')):
        if elf.string((SI_GOT + elf.word(literal)) & 0xffffffff) != expected:
            raise ValueError('Unexpected enum formatter literal at %#x' % literal)
    return {
        'si_sha256': elf.sha256,
        'instruction_anchors': len(WORDS),
        'block_flag': {'address': hex(flag_address), 'mask': hex(CARPLAY_BLOCK_MASK)},
        'test_results': {'failed': TEST_FAILED, 'passed': TEST_PASSED,
                         'no_device': TEST_NO_DEVICE},
        'verified_branch': {'entry': '0x17ec6c', 'cleared_method': CARPLAY_METHOD_MASK},
        'downtime_entry': {'address': '0x184378', 'admitted_app': GAL_APP_ID,
                           'rejected_carplay_app': CARPLAY_APP_ID},
        'timer_callback': '0x184d4c',
        'scope': 'Selected static boundaries; no runtime/defer/ownership proof',
    }


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('si', type=Path, help='Saved smartphone_integrator ELF')
    args = parser.parse_args()
    print(json.dumps(inspect(args.si), indent=2))
