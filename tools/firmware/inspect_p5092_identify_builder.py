#!/usr/bin/env python3
"""Hash-pinned offline evidence for P5092 Identify builders; no HU access."""
import argparse
import json
from pathlib import Path
import struct
# Support both direct execution and package imports from outside the checkout.
import sys
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.inspect_p5092_wireless_path import SavedELF, FILES


def word(elf, address):
    return struct.unpack('<I', elf.read(address, 4))[0]


def bl_target(instruction, address):
    if instruction & 0xff000000 != 0xeb000000:
        raise ValueError('Expected unconditional ARM BL')
    delta = instruction & 0xffffff
    if delta & 0x800000:
        delta -= 0x1000000
    return address + 8 + delta * 4


def inspect(root):
    path, digest = FILES['vfs']
    elf = SavedELF(root / path, digest)
    builders = {}
    for name, call, expected in [('sent_messages', 0xe4040, 0xdc72c),
                                  ('received_messages', 0xe40c4, 0xdd8c0),
                                  ('transports', 0xe41f4, 0xe34f4)]:
        target = bl_target(word(elf, call), call)
        if target != expected:
            raise ValueError('Unexpected builder call')
        builders[name] = {'call': hex(call), 'target': hex(target)}
    groups = []
    for address in range(0xe34f4, 0xe3e24, 4):
        instruction = word(elf, address)
        if instruction & 0xff000000 == 0xeb000000 and bl_target(instruction, address) == 0x2ba44:
            # All three observed sites set r1 immediately before mov r2,r6.
            move = word(elf, address - 8)
            if move & 0xffffff00 != 0xe3a01000:
                raise ValueError('Unknown AddGroup ID producer')
            groups.append({'call': hex(address), 'tlv': hex(move & 0xff)})
    if [g['tlv'] for g in groups] != ['0x10', '0x11', '0xf']:
        raise ValueError('Unexpected transport AddGroup sites')
    checks = {
        'sent_tlv6': (0xdc920, 0xe3a01006),
        'received_tlv7': (0xddaa4, 0xe3a01007),
        'usb_carplay_child4': (0xe3d24, 0xe3a01004),
        'transport_type1_compare': (0xe3634, 0xe3530001),
        'transport_type2_compare': (0xe363c, 0xe3530002),
    }
    for name, (address, expected) in checks.items():
        if word(elf, address) != expected:
            raise ValueError('Instruction mismatch: ' + name)
    state_calls = {}
    for name, address, expected in [
            ('init_transport_type', 0xe5864, 0x12bf4c),
            ('get_transport_param1', 0x12c004, 0x2a424),
            ('get_transport_param2', 0x12c168, 0x2a424),
            ('retain_config_pool', 0xe5ba8, 0x5c940)]:
        if bl_target(word(elf, address), address) != expected:
            raise ValueError('State call mismatch: ' + name)
        state_calls[name] = {'call': hex(address), 'target': hex(expected)}
    path, dio_hash = FILES['dio']
    dio = SavedELF(root / path, dio_hash)
    for address, expected in [(0x17a3b4, 0xe3a00051), (0x17c040, 0xe3a00050)]:
        if word(dio, address) != expected:
            raise ValueError('Unexpected message configuration index')
    config_keys = {}
    for index, descriptor, expected in [(0x0a, 0x1a7200, 'device'),
                                        (0x50, 0x1a6f88, 'MessagesSentByAccessory'),
                                        (0x51, 0x1a6ea8, 'MessagesReceivedFromDevice')]:
        pointers = struct.unpack('<2I', dio.read(descriptor, 8))
        names = [dio.read(ptr, 80).split(b'\0')[0].decode('ascii') for ptr in pointers]
        if names != ['iap2', expected]:
            raise ValueError('Unexpected configuration path')
        config_keys[hex(index)] = {'descriptor': hex(descriptor), 'path': names}
    for address, expected in [(0x17cffc, 0xe3a0c001), (0x17d078, 0xe3a0c001)]:
        if word(dio, address) != expected:
            raise ValueError('Unexpected hard-coded transport metadata')
    connect_calls = {}
    for address, target in [(0x166558, 0x155560), (0x155598, 0x164744),
                            (0x1555cc, 0x12e104), (0x155604, 0x129468),
                            (0x1294a0, 0x129a8c), (0x1294c0, 0x1126d4)]:
        if bl_target(word(dio, address), address) != target:
            raise ValueError('Unexpected connect call')
        connect_calls[hex(address)] = hex(target)
    for address, target in [(0x1a38e8, 0x12964c), (0x1a5784, 0x17c3e0)]:
        if word(dio, address) != target:
            raise ValueError('Unexpected connect virtual slot')
    return {'sha256': digest, 'dio_sha256': dio_hash, 'state_calls': state_calls,
            'connect_calls': connect_calls,
            'config_keys': config_keys,
            'dio_message_config_indices': {'sent': '0x50', 'received': '0x51'}, 'builders': builders, 'transport_add_group_sites': groups,
            'checked_instructions': {name: hex(address) for name, (address, _) in checks.items()},
            'scope': 'Only direct AddGroup calls in Identfiy_Transports; not proof about all firmware paths'}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('root', type=Path)
    args = parser.parse_args()
    print(json.dumps(inspect(args.root), indent=2))
