#!/usr/bin/env python3
"""Verify P5092 iAP list request seams offline; no device access or firmware execution."""
import argparse
import json
import struct
from pathlib import Path

# Support both direct execution and package imports from outside the checkout.
import sys
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.inspect_p5092_wireless_path import FILES, SavedELF, consumer_route


def expect(elf, address, value):
    if elf.word(address) != value:
        raise ValueError('Unexpected instruction/data at %#x' % address)


def defined_global_relocation(elf, address, expected_name):
    """Resolve a defined ELF32 R_ARM_GLOB_DAT, without loading the firmware."""
    raw = elf.raw
    shoff = struct.unpack_from('<I', raw, 32)[0]
    shsize, shcount = struct.unpack_from('<HH', raw, 46)
    sections = [struct.unpack_from('<10I', raw, shoff + i * shsize)
                for i in range(shcount)]
    matches = []
    for section in sections:
        if section[1] != 9:  # SHT_REL
            continue
        for offset in range(section[4], section[4] + section[5], section[9]):
            target, info = struct.unpack_from('<II', raw, offset)
            if target != address:
                continue
            if info & 255 != 21:  # R_ARM_GLOB_DAT
                raise ValueError('Unexpected relocation kind')
            symbols = sections[section[6]]
            symbol = struct.unpack_from('<IIIBBH', raw,
                                        symbols[4] + (info >> 8) * symbols[9])
            strings = sections[symbols[6]]
            start = strings[4] + symbol[0]
            name = raw[start:raw.index(b'\0', start)].decode('ascii')
            if name != expected_name or symbol[5] == 0:
                raise ValueError('Unexpected or undefined relocation symbol')
            matches.append(symbol[1])
    if len(matches) != 1:
        raise ValueError('Expected exactly one defined global relocation')
    return matches[0]


def inspect_list_callback(vfs, sdk, base, dio):
    # Per-message allocation/store, followed by the internal virtual callback.
    for address, value in {
        0xf98ac: 0xe3a00060, 0xf98b4: 0xeb03c8d9,
        0xf9908: 0xebfcccb5, 0xf9ab8: 0xebfcc8ad,
        0xfa098: 0xe5933010,
    }.items():
        expect(vfs, address, value)
    # ARM member-function pointer: first word is slot, second word encodes
    # (this-adjustment << 1) | virtual. Do not apply the non-ARM encoding.
    member = (0x124298 + 8 + base.word(0x1245cc)
              + base.word(0x1245d4)) & 0xffffffff
    expect(base, member, 0x10)
    expect(base, member + 4, 1)
    for address, value in {
        0x124298: 0xe08f9009, 0x124324: 0xe0891001,
        0x124338: 0xe8910003, 0x124378: 0xeb0008ff,
        0x124384: 0xebfffded, 0x126398: 0xe3130001,
        0x1263b0: 0x179230c3, 0x1263b8: 0x17935005,
        0x1263f0: 0xe12fff35,
    }.items():
        expect(base, address, value)
    # SDK's internal adapter has two destructor slots before its callbacks.
    # Open(options + 0x10) installs the external interface at adapter + 8.
    for address, value in {
        0x58498: 0xe08f5005, 0x584dc: 0xe0858008,
        0x5855c: 0xe2880038, 0x58568: 0xe5840088,
        0x5b6e4: 0xe5983010, 0x5b6ec: 0x15853090,
        0x57248: 0xe5900008, 0x57260: 0xe5911000,
        0x57264: 0xe5933008, 0x57268: 0xe12fff33,
    }.items():
        expect(sdk, address, value)
    adapter_table = (0x58498 + 8 + sdk.word(0x58644)
                     + sdk.word(0x58650) + 0x38) & 0xffffffff
    expect(sdk, adapter_table + 0x10, 0x57248)
    if sdk.string(sdk.word(sdk.word(adapter_table - 4) + 4)) != (
            'N12_GLOBAL__N_123CinemoIAPCommunicationsE'):
        raise ValueError('Unexpected SDK adapter RTTI')
    # DIO passes its +0x30 interface in Open options +0x10, and that interface's
    # third callback is a thunk to return-zero. Resolve the constructor's GOT
    # relocation; reading its on-disk zero as an address would be incorrect.
    for address, value in {
        0x179c74: 0xe08f6006, 0x179ccc: 0xe59f3190,
        0x179cd4: 0xe7963003, 0x179d10: 0xe28320e0,
        0x179d14: 0xe5842030, 0x17c91c: 0xe28620a0,
        0x17c920: 0xe58d2058, 0x17d308: 0xe2863030,
        0x17d30c: 0xe58630b0, 0x17d598: 0xe59d3058,
        0x17d5a8: 0xe59d404c, 0x17d5ac: 0xe12fff34,
        0x1782b0: 0xe2400030, 0x1782b4: 0xeaffffff,
        0x1782b8: 0xe3a00000, 0x1782bc: 0xe12fff1e,
    }.items():
        expect(dio, address, value)
    got = 0x179c74 + 8 + dio.word(0x179e4c) + dio.word(0x179e64)
    dio_table = defined_global_relocation(
        dio, got, '_ZTVN3dio18CIAP2ServiceCinemoE') + 0xe0
    expect(dio, dio_table + 8, 0x1782b0)
    return {
        'internal_member_pointer_va': hex(member),
        'internal_virtual_slot': '0x10',
        'sdk_adapter_vtable_va': hex(adapter_table),
        'sdk_list_forwarder_va': '0x57248',
        'external_virtual_slot': '0x08',
        'dio_interface_vtable_va': hex(dio_table),
        'dio_list_thunk_va': '0x1782b0',
        'dio_list_body_va': '0x1782b8',
        'dio_list_body': 'return 0; no list reads, writes or downstream calls',
        'scope': 'Static configured callback path, not runtime delivery proof',
        'snapshot_or_delta': 'not established by these forwarding/no-op handlers',
    }


def inspect(root):
    images = {name: SavedELF(root / path, digest)
              for name, (path, digest) in FILES.items()}
    vfs, sdk, base = (images[name] for name in ('vfs', 'sdk', 'base'))
    # SDK wrappers dispatch the original arguments to virtual +0x84/+0x88.
    for address, value in {
        0x9b8c8: 0xe5903000, 0x9b8d0: 0xe5933084, 0x9b8d4: 0xe12fff33,
        0x9b8dc: 0xe5903000, 0x9b8e4: 0xe5933088, 0x9b8e8: 0xe12fff33,
    }.items():
        expect(sdk, address, value)
    expect(vfs, 0x47554, 0xe1a06001)  # r1 request pointer -> r6
    request_base = (0x47560 + 8 + vfs.word(0x47720)) & 0xffffffff
    label = vfs.string((request_base + vfs.word(0x4772c)) & 0xffffffff)
    if label != 'IAPDevice::StartListUpdates':
        raise ValueError('Unexpected request label')
    fields = []
    specs = [
        ('REQUESTRECENTSLIST', 0x475a8, 0x47730, 0, 1),
        ('RECENTSLISTMAX', 0x475c0, 0x47734, 2, 2),
        ('RECENTSLISTCOMBINE', 0x475d8, 0x47738, 4, 1),
        ('RECENTSLIST_LABELVALID', 0x475f0, 0x4773c, 0x14, 1),
        ('RECENTSLIST_ADDRESSBOOKIDVALID', 0x47608, 0x47740, 0x1c, 1),
        ('RECENTSLIST_UNIXTIMESTAMPVALID', 0x47620, 0x47744, 0x30, 1),
        ('RECENTSLIST_DURATIONVALID', 0x47638, 0x47748, 0x40, 1),
        ('REQUESTFAVORITESLIST', 0x47650, 0x4774c, 0x50, 1),
        ('FAVORITESLISTMAX', 0x47668, 0x47750, 0x52, 2),
        ('FAVORITESLIST_LABELVALID', 0x47680, 0x47754, 0x60, 1),
        ('FAVORITESLIST_ADDRESSBOOKIDVALID', 0x47698, 0x47758, 0x68, 1),
    ]
    for name, load, pool, offset, width in specs:
        instruction = (0xe5d63000 | offset) if width == 1 else (
            0xe1d630b0 | ((offset & 0xf0) << 4) | (offset & 15))
        expect(vfs, load, instruction)
        if vfs.string((request_base + vfs.word(pool)) & 0xffffffff) != name:
            raise ValueError('Unexpected field name: ' + name)
        fields.append({'name': name, 'request_offset': hex(offset),
                       'read_width': width, 'load_va': hex(load)})
    # ListUpdate::store copies a 32-byte header, then two separate entry arrays.
    for address, value in {
        0x123518: 0xe5946004, 0x123744: 0xe5946014,
        0x12366c: 0xe3a02048, 0x123670: 0xe5957008,
    }.items():
        expect(base, address, value)
    # Native semantic message construction/dispatch, independent of catalog names.
    for address, value in {
        0xfbb24: 0xe3041170, 0xfb154: 0xe3041172,
        0xe49e4: 0xe3042171, 0xe4d10: 0xeb0052da,
        0xfbd84: 0xe1d620b2, 0xfbdc0: 0xe5d6c004,
    }.items():
        expect(vfs, address, value)
    return {
        'wire': {'start': '0x4170', 'update': '0x4171', 'stop': '0x4172',
                 'update_parser_va': '0xf9880', 'recent_entry_parser_va': '0xf7f70'},
        'status': 'verified-static-not-on-unit',
        'sha256': {name: elf.sha256 for name, elf in images.items()},
        'sdk_start_va': '0x9b8c8', 'sdk_start_virtual_offset': '0x84',
        'sdk_stop_va': '0x9b8dc', 'sdk_stop_virtual_offset': '0x88',
        'vfs_request_entry_va': '0x47540', 'request_fields': fields,
        'list_copy_va': '0x1234f0', 'list_callback_va': '0x124280',
        'typed_list_callback': inspect_list_callback(vfs, sdk, base, images['dio']),
        'raw_dio_4171_route': consumer_route(images['dio'], 0x4171),
        'limits': [
            'Request offsets are native ABI fields, not wire TLV IDs.',
            'Entry field meanings and pagination are not yet reconstructed.',
            'The raw DIO branch does not describe all Cinemo typed callbacks.',
            'No request has been sent; iPhone acceptance and list completeness are unverified.',
        ],
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('firmware_root', type=Path,
                        help='Saved root containing eso/bin/apps and mnt/app/armle/usr/lib')
    args = parser.parse_args()
    print(json.dumps(inspect(args.firmware_root), indent=2))


if __name__ == '__main__':
    main()
