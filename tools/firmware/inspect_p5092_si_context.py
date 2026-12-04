#!/usr/bin/env python3
"""Verify saved P5092 SI context evidence offline; never connects to the HU."""
import argparse
import json
from pathlib import Path
import struct

# Support both direct execution and package imports from outside the checkout.
import sys
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.inspect_p5092_identify_builder import bl_target
from tools.firmware.inspect_p5092_wireless_path import FILES, SavedELF


SI_PATH = 'eso/bin/apps/smartphone_integrator'
SI_HASH = 'ac614c59f9b022b55151f2fef7983dca65631a2223830aa8ac83199305069239'


def word(elf, address):
    return struct.unpack('<I', elf.read(address, 4))[0]


def expect(elf, address, expected):
    if word(elf, address) != expected:
        raise ValueError('Unexpected word at ' + hex(address))


def string(elf, address):
    return elf.read(address, 256).split(b'\0')[0].decode('ascii')


def inspect(root):
    path, digest = FILES['dio']
    dio = SavedELF(root / path, digest)
    si = SavedELF(root / SI_PATH, SI_HASH)
    checks = {
        0x1a4e18: 0x165338,  # CSIService first virtual method: initService
        0x1a4e1c: 0x16651c,  # setupService
        0x165338: 0xe5913000,  # incoming SharedPtr storage
        0x165360: 0xe591c004,  # incoming device pointer
        0x1653c4: 0xe59ce00c,  # logged connector type
        0x1653cc: 0xe5dcc01c,  # logged exlapGranted byte
        0x1653dc: 0xe2850f92,  # destination this + 0x248
        0x1665a4: 0xe5d32000,  # stack number for PPS path
        0x1665c0: 0xe59f31dc,  # role-swap pointer offset literal
        0x1665c4: 0xe7949003,  # load command pointer from GOT-relative slot
        0x1667a4: 0xffffc318,
        0x1a20d8: 0x19a0b8,
    }
    for address, value in checks.items():
        expect(dio, address, value)
    for address, target in [(0x1653e0, 0x113178), (0x16664c, 0x175bc4)]:
        if bl_target(word(dio, address), address) != target:
            raise ValueError('Unexpected call at ' + hex(address))
    command = string(dio, 0x19a0b8)
    if command != 'role_swap::DigitaliPodOut':
        raise ValueError('Unexpected PPS command')
    if string(dio, 0x199fe4) != '/ramdisk/pps/device/usb_ctrl%u':
        raise ValueError('Unexpected PPS path')
    labels = {}
    for address, value, label in [(0x1bdd04, 0xe0, 'WIRELESS'),
                                   (0x1bdb8c, 0x208, 'WIRELESS_HANDSET'),
                                   (0x1bdcbc, 8, 'MASS_STORAGE'),
                                   (0x1bdb7c, 0x206, 'ETHERNET')]:
        expect(si, address, value)
        if string(si, word(si, address + 4)) != label:
            raise ValueError('Unexpected enum label')
        labels[label] = {'entry': hex(address), 'value': hex(value)}
    sender_checks = {
        0x16e424: 0xe59533d4,  # DataProxy connector type
        0x16e428: 0xe586300c,  # AppInitInfo +0xc
        0x16e464: 0xe5952408,  # EXLAP input
        0x16e470: 0xe3520001,
        0x16e47c: 0xe5c62038,  # AppInitInfo +0x38
        0x174bcc: 0xe596300c,
        0x174bd8: 0xe585300c,  # SDeviceInfo connector type
        0x174bfc: 0xe5d60038,
        0x174c0c: 0xe5c2001c,  # SDeviceInfo exlapGranted
        0x174c24: 0xe5933000,  # init interface slot 0
        0x174c28: 0xe12fff33,
        0x174860: 0xe5933004,  # setup interface slot 4
        0x174864: 0xe12fff33,
        0x173f68: 0xe3500001,
        0x173f74: 0xe3500002,
        0x173fc4: 0xffff0e8c,  # OLD string relative to GOT
        0x173fc0: 0xffff0e90,  # NEW string relative to GOT
        0x186b24: 0xe24b2002,  # reported-state switch starts at 2
        0x186cf8: 0xe3510001,  # previous state == 1
    }
    for address, value in sender_checks.items():
        expect(si, address, value)
    sender_calls = {}
    for address, target in [(0x18767c, 0x16e2dc), (0x187688, 0x174acc),
                            (0x187690, 0x174828)]:
        if bl_target(word(si, address), address) != target:
            raise ValueError('Unexpected sender call at ' + hex(address))
        sender_calls[hex(address)] = hex(target)
    for address, label in [(0x1b3044, 'OLD'), (0x1b3048, 'NEW'),
                            (0x1b2730, 'STARTED'), (0x1a549c, 'STARTING')]:
        if string(si, address) != label:
            raise ValueError('Unexpected state/connector label')
    launch_calls = {}
    for address, target in [(0x186e84, 0x184b60),
                            (0x184bc8, 0x18aedc), (0x184c54, 0x18aedc),
                            (0x18b2a8, 0x1158b0), (0x18b6a0, 0x115220),
                            (0x166b50, 0x12dc18), (0x12dc24, 0x12ef78),
                            (0x12ef98, 0x12ef3c), (0x17425c, 0x170cb4)]:
        if bl_target(word(si, address), address) != target:
            raise ValueError('Unexpected launch/event call at ' + hex(address))
        launch_calls[hex(address)] = hex(target)
    for address, expected in {
            0x184c74: 0xe3a06001,  # STARTING after successful launch
            0x184c7c: 0xe58864dc,
            0x166b40: 0xe3a03002,  # proxyAlive posts STARTED
            0x166b44: 0xe5213004,
            0x12dc3c: 0xe580c01c,  # AppState event payload
            0x18b390: 0xe2200001,  # helper converts result to boolean
            0x18b6a8: 0xca000288,  # positive ProcessTNG start result
            0x186b9c: 0xea0000b7,  # PREPARED switch branch -> 0x186e80
    }.items():
        expect(si, address, expected)
    service_state_map = struct.unpack('<7I', si.read(0x1b217c, 28))
    if service_state_map != (0, 5, 11, 3, 7, 10, 12):
        raise ValueError('Unexpected service state conversion')
    if string(si, 0x1b131c) != 'proxyAlive':
        raise ValueError('Unexpected proxy callback label')
    prepare_calls = {}
    for address, target in [(0x1880a8, 0x168f18), (0x1880c0, 0x16924c),
                            (0x1880d4, 0x169488), (0x1880ec, 0x168f7c),
                            (0x188104, 0x169508), (0x1882e8, 0x185bd4),
                            (0x1882fc, 0x1800a0), (0x1803c4, 0x12629c),
                            (0x1262e4, 0x125f80), (0x125fa0, 0x125f2c),
                            (0x17f368, 0x12dc18), (0x17f5f4, 0x12dc18)]:
        if bl_target(word(si, address), address) != target:
            raise ValueError('Unexpected prepare call at ' + hex(address))
        prepare_calls[hex(address)] = hex(target)
    for address, expected in {
            0x168f8c: 0xe2824001,  # app ID + 1 for switch
            0x168fec: 0xea00000d,  # CarPlay -> 0x169028
            0x169048: 0xe7e000d0,  # extract bit 1
            0x185d0c: 0xe585c4d8,  # selected app ID
            0x17f35c: 0xe3a03011,  # PREPARED
            0x17f5e8: 0xe3a0300b,  # ERROR_SETUP
            0x180210: 0xe3a03001,  # preparing handler state
            0x18021c: 0xe3a03010,  # PREPARING
            0x1803c8: 0xe1c503f8,  # SwitchPort job ID at +0x38
    }.items():
        expect(si, address, expected)
    device_flag_checks = {
        0x1b26fc: 0x40,  # CONNECTION_FLAG_REPORT_CARPLAY_SUPPORTED
        0x1b2f5c: 1,  # DEVICE_FLAG_CARPLAY_VERIFIED
        0x1b270c: 0x1000,  # DEVICE_FLAG_CARPLAY_TEMPORARY_BLOCKED
        0x17c214: 0xe5832018,  # write connection methods to record payload
        0x17c878: 0xe3800002,  # temporary CarPlay method bit
        0x17c894: 0xe3c33002,  # clear after deactivateDevice
        0x17c8c0: 0xe3822002,  # enabled method bit
        0x17de8c: 0xe3c2200a,  # tested-result branch clears bits 1 and 3
        0x169420: 0xe5d033f1,
        0x169428: 0xe3500003,
        0x169430: 0x02030001,
    }
    for address, expected in device_flag_checks.items():
        expect(si, address, expected)
    for address, target in [(0x17c0b4, 0x16eee4), (0x17c88c, 0x17f088),
                            (0x17c8ac, 0x1693b0), (0x17c254, 0x17ed48),
                            (0x17dfa0, 0x168d3c), (0x17dfac, 0x12d8c8)]:
        if bl_target(word(si, address), address) != target:
            raise ValueError('Unexpected device call at ' + hex(address))
    test_calls = {}
    for address, target in [(0x17efd8, 0x17eb74), (0x17ec2c, 0x12619c),
                            (0x1261d0, 0x125e7c), (0x195a04, 0x19b640),
                            (0x19b6d8, 0x19b1ac), (0x19b18c, 0x115d0c),
                            (0x19b28c, 0x115850), (0x19b1fc, 0x115658),
                            (0x19b760, 0x19b0b8), (0x195af0, 0x19acf4),
                            (0x195a54, 0x127614), (0x12762c, 0x126dc0),
                            (0x126de0, 0x126d70)]:
        if bl_target(word(si, address), address) != target:
            raise ValueError('Unexpected CarPlay test call at ' + hex(address))
        test_calls[hex(address)] = hex(target)
    for address, expected in {0x1bee50: 0x12565c, 0x1c1cec: 0x195978,
                              0x1959fc: 0xe3a02001,
                              0x19b678: 0x13a06000,
                              0x19b754: 0xe2533030,
                              0x19b0e4: 0xe5c35006,
                              0x12764c: 0xe5805028,
                              0x12763c: 0xe5c0602c}.items():
        expect(si, address, expected)
    for pointer, expected in [(0x1c3874, 'carplaytest'), (0x1c3884, 'device'),
                               (0x1c389c, '/dev/media-con-ctrl')]:
        if string(si, word(si, pointer)) != expected:
            raise ValueError('Unexpected media controller constant')
    for address, expected in [(0x1bb838, 'carplaytestcapchk'),
                               (0x1bb84c, 'carplaytestreset'),
                               (0x1bb860, 'carplaytestroleswitch'),
                               (0x1bb878, 'carplaytestnoreset')]:
        if string(si, address) != expected:
            raise ValueError('Unexpected CarPlay response marker')
    coding_checks = {
        0x1655dc: 0xe2840e4f,  # controller +0x4f0
        0x1655e4: 0xe3a02005,  # five app-coding bytes
        0x1655e8: 0xe2800008,  # destination +0x4f8
        0x16602c: 0xe5840518,  # USB coding at controller+0x518
        0x166030: 0xe2840f42,  # DataProxy at controller+0x108
        0x169424: 0xe5900410,  # USB coding at DataProxy+0x410
        0x169428: 0xe3500003,  # IPOD
        0x169430: 0x02030001,  # CarPlay coding bit 0
        0x12d8e4: 0xe580501c,  # DeviceUpdated device ID
        0x1bf828: 0x12fab8,   # DeviceUpdated executor
        0x12fb20: 0xe593303c,  # broadcast listener slot
        0x12fb6c: 0xe593303c,  # targeted listener slot
    }
    for address, expected in coding_checks.items():
        expect(si, address, expected)
    for address, target in [(0x1655ec, 0x115304), (0x165fe4, 0x13008c),
                            (0x12d8d4, 0x12ea2c), (0x12ea4c, 0x12e9f0)]:
        if bl_target(word(si, address), address) != target:
            raise ValueError('Unexpected coding/event call at ' + hex(address))
    for address, expected in [(0x1b0ab4, 'onEvent_appCodingChanged'),
                               (0x1b1364, 'onEvent_usbChanged'),
                               (0x1a30a0, 'IPOD'), (0x1a4ee0, 'USB_FULL'),
                               (0x1a4ed0, 'CHARGING_ONLY')]:
        if string(si, address) != expected:
            raise ValueError('Unexpected coding label at ' + hex(address))
    return {'dio_sha256': digest, 'smartphone_integrator_sha256': SI_HASH,
            'context': {'init': '0x165338', 'shared_ptr_offset': '0x248',
                        'device_pointer_offset': '0x24c',
                        'connector_type_offset': '0xc', 'exlap_offset': '0x1c'},
            'pps_command': command, 'enum_entries': labels,
            'sender_calls': sender_calls,
            'launch_calls': launch_calls,
            'prepare_calls': prepare_calls,
            'device_flag_checks': [hex(address) for address in device_flag_checks],
            'test_calls': test_calls,
            'coding_checks': [hex(address) for address in coding_checks],
            'service_state_to_app_state': service_state_map,
            'connector_types': {'0': 'NONE', '1': 'OLD', '2': 'NEW'},
            'scope': 'Selected static evidence; does not establish all launch paths or runtime success'}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('root', type=Path, help='Saved files root containing eso/ and mnt/')
    args = parser.parse_args()
    print(json.dumps(inspect(args.root), indent=2))
