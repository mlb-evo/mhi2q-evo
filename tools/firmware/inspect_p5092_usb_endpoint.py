#!/usr/bin/env python3
"""Inspect the saved P5092 USB resource-manager boundary; no HU connection.

Hash-pinned static ARM reads, not execution or proof of runtime unplug behavior.
"""
import argparse
import json
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.inspect_p5092_loader import plt_import

DRIVER_SHA256 = '2eb223c648ab8c27ce5d61fc61c0bcd3df92f9d9dab8a87050af6f7bbf8992ce'


def inspect(path):
    elf = SavedELF(path, DRIVER_SHA256)

    def require_word(address, expected):
        if elf.word(address) != expected:
            raise ValueError('Unexpected instruction at %#x' % address)

    def imported_call(address, expected):
        actual = plt_import(elf, elf.arm_bl_target(address))
        if actual != expected:
            raise ValueError('Unexpected import at %#x: %s' % (address, actual))

    # General positive PC-relative LDR, with arbitrary destination register.
    def register_literal(address):
        instruction = elf.word(address)
        if instruction & 0xffff0000 != 0xe59f0000:
            raise ValueError('Expected PC-relative ARM load at %#x' % address)
        return elf.word(address + 8 + (instruction & 0xfff))

    require_word(0x4c90, 0xe08f4004)  # ADD r4, pc, r4
    base = (0x4c98 + register_literal(0x4c84)) & 0xffffffff
    imported_call(0x51b4, 'iofunc_func_init')
    imported_call(0x5208, 'iofunc_attr_init')
    imported_call(0x52a4, 'resmgr_attach')
    # resmgr_io_funcs_t follows nfuncs/read/write/close_ocb/stat/notify/devctl.
    handlers = {}
    for name, load, store, expected_store in (
            ('read', 0x51b8, 0x51c8, 0xe58d3028),
            ('write', 0x51cc, 0x51d8, 0xe58d302c),
            ('notify', 0x51dc, 0x51e4, 0xe58d3038),
            ('close_ocb', 0x51e8, 0x51f0, 0xe58d3030)):
        require_word(store, expected_store)
        handlers[name] = hex((base + register_literal(load)) & 0xffffffff)
    require_word(0x51f8, 0xe30511b6)  # attribute mode 0x51b6
    imported_call(0x38e0, 'iofunc_notify_remove')
    require_word(0x38f4, 0xeafff76c)  # tail B to close_ocb_default
    if plt_import(elf, 0x16ac) != 'iofunc_close_ocb_default':
        raise ValueError('Unexpected close default')
    imported_call(0x4604, 'iofunc_notify')
    require_word(0x45c8, 0xc3a0a203)  # ready mask INPUT|OUTPUT
    require_word(0x4684, 0xe3a0a202)  # empty mask OUTPUT
    return {
        'driver_sha256': elf.sha256,
        'method': 'hash-pinned static ARM inspection',
        'resource_manager_init': 'iofunc_func_init; four IO callback overrides',
        'custom_handlers': handlers,
        'open_devctl_unblock': 'default slots retained in this registration boundary',
        'attribute_mode': '0x51b6',
        'notify_with_data': 'INPUT|OUTPUT (0x30000000)',
        'notify_without_data': 'OUTPUT (0x20000000)',
        'notify_definition_source': 'QNX 6.5 SDK sys/iomgr.h',
        'close': ['iofunc_notify_remove', 'iofunc_close_ocb_default'],
        'limits': ['not a QNX execution test', 'no exclusive-open guarantee',
                   'pending read/write completion on unplug remains unverified'],
    }


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('driver', type=Path)
    args = parser.parse_args()
    print(json.dumps(inspect(args.driver), indent=2))
