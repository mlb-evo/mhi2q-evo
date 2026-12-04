#!/usr/bin/env python3
"""Verify selected P5092 BT key-loading/lookup boundaries in saved ELF files.

Host-only, stdlib, hash pinned. Does not execute firmware, access the HU,
read saved pairing keys, or establish a supported runtime key-import API.
"""
import argparse
import json
from pathlib import Path
import struct

# Support both direct execution and package imports from outside the checkout.
import sys
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.inspect_p5092_wireless_path import SavedELF, FILES, consumer_route
from tools.firmware.inspect_p5092_wireless_integration import BT_STACK_HASH, expect_words


def inspect(stack_path, dio_path):
    stack = SavedELF(stack_path, BT_STACK_HASH)
    dio = SavedELF(dio_path, FILES['dio'][1])
    expect_words(stack, {
        0x2bdd28: 0x11ea20,      # BluetoothServices vtable first method
        0x11eaf0: 0xe59d1144,   # input records argument
        0x1329d0: 0xe1c010b0,   # clear list count before filling it
        0x132a88: 0xe5931010,   # record key-array storage
        0x132aa8: 0xe5cc100c,   # key byte -> BDS record +0xc
        0x132ad0: 0xe5d31008,   # record key type
        0x132ad4: 0xe5c21008,   # -> BDS record +0x1c
        0x132adc: 0xe5d33018,   # additional security byte
        0x132ae4: 0xe5c23009,   # -> BDS record +0x1d
        0x11eaf8: 0xe5d531b0,   # running-state check is AFTER loading
        0x11eafc: 0xe3530000,
        0x11eb00: 0x1a000081,
        0x1e1240: 0xe3a01016,   # HCI parameter length 22
        0x1e1244: 0xe300040b,   # Link Key Request Reply opcode
    })
    calls = {
        0x11eae0: 0x132bd4, 0x11eaec: 0x132bd4,
        0x11eaf4: 0x132988,  # startBtStack -> bulk loader
        0x1e105c: 0x1dc3b0,  # security operation -> BDS lookup
        0x1dc400: 0x132d34,  # -> singleton record lookup/copy
        0x132d44: 0x132bd4, 0x132d50: 0x13247c,
        0x132d68: 0x116e80,  # memcpy of the record
        0x1e1204: 0x116e80,  # copy 16 key bytes to command
        0x1e1248: 0x1d2430,  # submit HCI command
    }
    for address, target in calls.items():
        if stack.arm_bl_target(address) != target:
            raise ValueError('Unexpected call at %#x' % address)
    for address, value in {
        0x27ca04: 'startBtStack',
        0x283150: 'BtLinkKeys',
        0x2a4fa4: 'Key exists - sending Link Key Request Reply command',
    }.items():
        if stack.string(address) != value:
            raise ValueError('Unexpected diagnostic string at %#x' % address)
    routes = [consumer_route(dio, mid) for mid in
              (0xb0, 0xb1, 0xb2, 0xb3, 0xb4, 0xb00, 0xb01, 0xb02, 0xb03)]
    if any(r['outcome'] != 'generic_logging_then_read_loop' for r in routes):
        raise ValueError('Unexpected dio OOB route')
    return {
        'sha256': {'btstack': stack.sha256, 'dio_manager': dio.sha256},
        'elf_executed': False,
        'scope': 'selected static instructions/calls; not whole-program proof',
        'key_path': ['startBtStack', 'BtLinkKeys bulk list replacement',
                     'security lookup', 'HCI Link Key Request Reply'],
        'calls': {hex(a): hex(t) for a, t in calls.items()},
        'dio_oob_routes': routes,
        'limits': ['btstack runtime hash not verified',
                   'no USB OOB codec or supported live importer established',
                   'no conclusion about other OOB consumers'],
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('btstack', type=Path)
    parser.add_argument('dio_manager', type=Path)
    args = parser.parse_args()
    try:
        result = inspect(args.btstack, args.dio_manager)
    except (OSError, ValueError, struct.error) as exc:
        parser.exit(1, '%s\n' % exc)
    print(json.dumps(result, indent=2))


if __name__ == '__main__':
    main()
