#!/usr/bin/env python3
"""Verify P5092 SendIAP2 boundaries offline; does not execute firmware."""
import argparse
import hashlib
import json
from pathlib import Path
import struct

CHECKS = {
    'sdk': ('a34a968e10b5193d9bd8ee80abd89d29e987d1b573a72f44d85865fd11ace73e', {
        0xB3244: 0x58914, 0x9B750: 0xE59CC03C,
        0x58958: 0xE594403C, 0x58960: 0x03A0A00D,
        0x589C8: 0xE59CC058, 0x5B8E0: 0xE12FFF33,
        0x5B900: 0xE3560000, 0x5BA24: 0xE285003C,
        0x5BA2C: 0xEB00056A,
    }),
    'vfs': ('7cb704189842a03e07cc1360813eda0e9175150df85facc65d6bac5427726fad', {
        0x21EE64: 0x123564, 0x123570: 0xE590A0C4,
        0x123598: 0xE590A0C8, 0x123604: 0xE59CC14C,
        0x21DE1C: 0x107398, 0x107404: 0xEBFF8234,
        0xE7CE0: 0xEAFFC11B, 0xD8178: 0xEB009526,
        0xFD660: 0xE5953158, 0xFD894: 0xE5D53133,
        0xFD898: 0xE3530001, 0xFD888: 0xE3A0300D,
    }),
}


def inspect(path, kind):
    data = path.read_bytes()
    digest = hashlib.sha256(data).hexdigest()
    expected, checks = CHECKS[kind]
    if digest != expected:
        raise ValueError('Unsupported %s firmware SHA-256' % kind)
    phoff = struct.unpack_from('<I', data, 28)[0]
    size, count = struct.unpack_from('<HH', data, 42)
    segments = [struct.unpack_from('<8I', data, phoff + i * size)
                for i in range(count)]
    verified = []
    for address, expected_word in checks.items():
        for ptype, offset, va, _, filesz, _, _, _ in segments:
            if ptype == 1 and va <= address and address + 4 <= va + filesz:
                actual = struct.unpack_from('<I', data, offset + address - va)[0]
                if actual != expected_word:
                    raise ValueError('Boundary mismatch at %#x' % address)
                verified.append(hex(address))
                break
        else:
            raise ValueError('Unmapped address %#x' % address)
    return {'sha256': digest, 'verified_boundaries': verified}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--sdk', type=Path, required=True)
    parser.add_argument('--vfs', type=Path, required=True)
    args = parser.parse_args()
    result = {kind: inspect(getattr(args, kind), kind) for kind in CHECKS}
    result['scope'] = 'Static boundary fingerprints, not runtime branch attribution'
    result['rc13_candidates'] = [
        'SDK: public object +0x3c is NULL',
        'Passthru: stored status +0xc4 or +0xc8',
        'Link: stored status +0x158',
        'Link: control selector 1 but byte +0x133 differs from 1',
    ]
    result['open_publication'] = 'SDK +0x3c published after successful inner Open (normal flags without 0x40)'
    result['elf_executed'] = False
    print(json.dumps(result, indent=2))


if __name__ == '__main__':
    main()
