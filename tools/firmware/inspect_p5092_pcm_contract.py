#!/usr/bin/env python3
"""Check the pinned P5092 PCM configure contract offline; never execute ELF."""
import argparse
import json
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.inspect_p5092_wireless_integration import AIRPLAY_HASH, expect_words


def inspect(path):
    elf = SavedELF(path, AIRPLAY_HASH)
    variants = []
    for name, mask, clear, params in (
        ('SingleThreadPolicy', 0x46b90, 0x46b98, 0x46c64),
        ('ObjectLockPolicy', 0x47d8c, 0x47d94, 0x47e60),
    ):
        expect_words(elf, {
            mask: 0xe3a01002,       # r1 = literal mask2
            clear: 0xe3a01000,      # memset value0
            clear + 4: 0xe3a02e2f,  # memset length752
            clear + 8: 0xe28d0010,  # params = sp+16
            clear + 24: 0xe3a03001, # r3 = mode/stop1
            clear + 32: 0xe3a0e002, # lr = start2
            clear + 40: 0xe58d31ec, # stop at params+476
            clear + 48: 0xe58dc1f8, # argument fragment at params+488
            clear + 52: 0xe58de1e8, # start at params+472
            clear + 56: 0xe58d1010, # channel at params+0
            clear + 60: 0xe58d3014, # mode at params+4
            params - 32: 0xe3a05001, # r5 = 1
            params - 8: 0xe58d5200,  # frags_max at params+496
            params - 4: 0xe58d51fc,  # frags_min at params+492
        })
        for call, target in ((mask + 4, 0x19ef4), (clear + 12, 0x1a944),
                             (params, 0x19678)):
            if elf.arm_bl_target(call) != target:
                raise ValueError('Unexpected PCM call at %#x' % call)
        variants.append({'policy': name, 'disable_call': hex(mask + 4),
                         'params_call': hex(params)})
    # Stock prepare obtains a distinct setup structure and reads its actual
    # fragment size. SDK offsetof checks independently identify these fields.
    expect_words(elf, {0x466b8: 0xe3a02fb6, 0x466a8: 0xe2846018,
                       0x466dc: 0xe2508000, 0x4673c: 0xe594e1e0,
                       0x479e8: 0xe3a02fb6, 0x479d8: 0xe2846048,
                       0x47a0c: 0xe2508000, 0x47a6c: 0xe594e210})
    for call in (0x466d8, 0x47a08):
        if elf.arm_bl_target(call) != 0x19f90:
            raise ValueError('Unexpected plugin_setup call at %#x' % call)
    return {'sha256': elf.sha256, 'variants': variants, 'disable_mask': 2,
            'params_zero_bytes': 752, 'start_mode': 2, 'stop_mode': 1,
            'frags_min': 1, 'frags_max': 1,
            'mixer_subchannel': 'zeroed; no override in the inspected configure bodies',
            'setup_calls': ['0x466d8', '0x47a08'], 'setup_zero_bytes': 728,
            'setup_fragment_offset': 456,
            'sdk_abi_check': 'tests/qnx_pcm_contract_abi.c',
            'runtime_success_verified': False}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('binary', type=Path)
    args = parser.parse_args()
    print(json.dumps(inspect(args.binary), indent=2))


if __name__ == '__main__':
    try:
        main()
    except (ValueError, OSError) as error:
        raise SystemExit(str(error)) from error
