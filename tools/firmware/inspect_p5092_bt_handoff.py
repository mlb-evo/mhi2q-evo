#!/usr/bin/env python3
"""Verify offline P5092 Bluetooth handoff seams; never execute firmware or SSH."""
import argparse
import json
import struct
from pathlib import Path

# Support both direct execution and package imports from outside the checkout.
import sys
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.inspect_p5092_wireless_integration import BLUETOOTH_HASH, BT_STACK_HASH, expect_words


def relative_string(elf, base, literal):
    return elf.string((base + elf.word(literal)) & 0xffffffff)


def relocation_symbol(elf, address):
    """Resolve a file-backed ELF32 REL target through its linked symbol table."""
    raw = elf.raw
    offset = struct.unpack_from('<I', raw, 32)[0]
    size, count = struct.unpack_from('<HH', raw, 46)
    sections = [struct.unpack_from('<10I', raw, offset + i * size) for i in range(count)]
    matches = []
    for section in sections:
        if section[1] != 9:  # SHT_REL
            continue
        symbols = sections[section[6]]
        strings = sections[symbols[6]]
        for at in range(section[4], section[4] + section[5], section[9]):
            target, info = struct.unpack_from('<II', raw, at)
            if target != address:
                continue
            name = struct.unpack_from('<I', raw, symbols[4] + (info >> 8) * symbols[9])[0]
            start = strings[4] + name
            end = raw.index(b'\0', start, strings[4] + strings[5])
            matches.append((info & 255, raw[start:end].decode('ascii')))
    if len(matches) != 1:
        raise ValueError('Expected one relocation at %#x' % address)
    return matches[0]


def inspect_spi_bt_state(app):
    """Reply slot 1 is Bluetooth state, a separate enum from smartphone mode."""
    expect_words(app, {0x1f0ce8: 0xe3510007,
                       0x1f104c: 0x03a07003, 0x1f1084: 0x03a07003,
                       0x1f1088: 0x13a07001, 0x1f110c: 0xe1a01007,
                       0x1f1124: 0xe5933004, 0x1f1128: 0xe12fff33})
    base = 0x1f0cec + app.word(0x1f0f0c)
    literals = (0x1f0f24, 0x1f0f28, 0x1f0f2c, 0x1f0f30,
                0x1f0f34, 0x1f0f38, 0x1f0f3c, 0x1f0f10)
    states = {i: relative_string(app, base, literal)
              for i, literal in enumerate(literals)}
    expected = ['BT_UNKNOWN', 'BT_ACTIVE', 'BT_NOT_READY', 'BT_NOT_ACTIVE',
                'BT_NOT_AVAILABLE_CODING', 'BT_NOT_AVAILABLE_ADAPTATION',
                'BT_NOT_AVAILABLE_FEC', 'BT_NOT_AVAILABLE_ERROR']
    if list(states.values()) != expected:
        raise ValueError('Unexpected SPI Bluetooth state labels')
    producer_base = 0x1f0f6c + app.word(0x1f11a0)
    if relative_string(app, producer_base, 0x1f11b0) != 'updateSpiBtState':
        raise ValueError('Unexpected reply state producer')
    return {'producer': '0x1f0f4c', 'method': 'updateSpiBtState',
            'reply_slot': 1, 'states': states,
            'profile_disconnect_acknowledgement': False}


def inspect(bluetooth_path, btstack_path):
    app = SavedELF(bluetooth_path, BLUETOOTH_HASH)
    stack = SavedELF(btstack_path, BT_STACK_HASH)
    expect_words(app, {
        0x256ad8: 0x1f1d88,  # first service implementation virtual slot
        0x256ae0: 0x1f0140,  # requestPrepareConnect, confirmed by log literal
        0x256ae4: 0x1f11c8,  # clientConnected, confirmed by log literal
        0x256ae8: 0x1ee740,  # client disconnect path
        0x1f1da8: 0xe1a06001,  # mode r1 -> r6
        0x1f1de0: 0xe3560004,  # logging enum switch upper bound
        0x1f1df4: 0xea00012e,  # mode 2 -> Carplay label
        0x1f1e48: 0xe2463001,  # action switch mode minus 1
        0x1f1e5c: 0xea000051,  # mode 2 -> non-device mode allocation
        0x1f1fac: 0xe3a00010,  # 16-byte non-device mode object
        0x1f1fe4: 0xe588600c,  # retain requested mode at object+0xc
        0x1f2160: 0xe3560002,  # separate preparation branch for Carplay
        0x1f2164: 0x0a00009a,
        0x1f23d4: 0xe3a00004,  # 4-byte generic preparation policy
        0x1f23fc: 0xe583c000,  # install vptr
        0x251f68: 0x1ed364,  # policy virtuals select devices/services
        0x251f6c: 0x1ed36c,
        0x1ed364: 0xe3a00001,
        0x1ed36c: 0xe3a00001,
        0x1ee790: 0xe59c7000,  # disconnect path loads first virtual slot
        0x1ee7a0: 0xe1a01006,  # r6==0 on this path: reset mode
        0x1ee7a8: 0xe12fff37,
        0x1f11c8: 0xe3510001,  # client count <=1 guard
        0x13b73c: 0xe30131d2,  # config-driven switch checks several independent states
        0x13b74c: 0xe30131d6,
        0x13b774: 0xe30131da,
    })
    expect_words(app, {
        0x256970: 0x1edc80,  # non-device doActivate virtual
        0x1edcd8: 0xe3a01000,  # switchAllowHFP(false)
        0x1edce4: 0xe3a01003,  # requested accessibility mode 3
        0x1edce8: 0xe3a02000,
        0x1edcf4: 0xeafcd0f2,  # tail call applySettingAccessibleMode
        0x122154: 0x03a07000,  # mode 3: first accessibility argument false
        0x12217c: 0xc3a08001,  # ordinary mode path sets second argument true
        0x122188: 0xe3a08001,
        0x1222b8: 0xe5933038,  # first accessibility virtual slot
        0x122348: 0xe5933040,  # second accessibility virtual slot
        0x1ee348: 0xe3a01001,  # deleting destructor: allow HFP
        0x1ee350: 0xe3a01001,  # reapply user accessibility
        0x1ee3f8: 0xe3a01001,  # non-deleting destructor: same restoration
        0x1ee400: 0xe3a01001,
        0x1ed410: 0xe3a00000,  # non-device service permission always false
        0x1ed48c: 0xe12fff33,  # permission dispatch to virtual +0xc
        0x11b3ec: 0xe3500000,  # any active mode suppresses reconnect branch
        0x11b3f0: 0x0a00001e,
        0x1ef580: 0xe591100c,  # second policy: service selection
        0x1ef584: 0xe12fff31,
        0x1ef58c: 0x0affffef,
        0x1f17a8: 0x1a000016,  # successful device completion repeats enumeration
        0x1f0684: 0x1a000019,  # successful service completion repeats enumeration
        0x1ed8c8: 0xe5965018,  # completion uses current mode, not captured epoch
        0x1ed8dc: 0xe5933010,  # current mode's activation virtual
        0x1ed8e0: 0xe12fff33,
        0x256aa8: 0x1edd84, 0x256aac: 0x1edd0c,  # final report destructors
    })
    app_calls = {
        0x1edcdc: 0x12c04c, 0x1ee34c: 0x12c04c, 0x1ee3fc: 0x12c04c,
        0x1ee358: 0x12267c, 0x1ee408: 0x12267c,
        0x11b3e8: 0x1ed448, 0x11ad18: 0x1ed468,
        0x1f1670: 0x1ef4c4, 0x1f180c: 0x1f125c,
        0x1f06f4: 0x1ef4c4, 0x1ef8ec: 0x19b344,
        0x1edd48: 0x1ed888, 0x1eddc0: 0x1ed888,
    }
    for site, target in app_calls.items():
        if app.arm_bl_target(site) != target:
            raise ValueError('Unexpected lifecycle call at %#x' % site)
    lifecycle_strings = {}
    for pc, literal, text_at, expected in (
        (0x1220ec, 0x12264c, 0x12265c, 'applySettingAccessibleMode'),
        (0x12c088, 0x12c174, 0x12c188, 'switchAllowHFP'),
        (0x122694, 0x122790, 0x1227a0, 'applyUserSettingAccessibleMode'),
        (0x1edc88, 0x1edcf8, 0x1edd08, 'doActivate'),
        (0x1ee2e8, 0x1ee378, 0x1ee38c, '~ActiveNonDeviceSmartphoneMode'),
        (0x11b2f8, 0x11b7f4, 0x11b818,
         '[%s::%s (%d)] Automatic reconnect deactivated by smartphone mode'),
    ):
        actual = relative_string(app, pc + 8 + app.word(literal), text_at)
        if actual != expected:
            raise ValueError('Unexpected lifecycle label at %#x' % text_at)
        lifecycle_strings[hex(text_at)] = actual
    expect_words(stack, {
        0x2be538: 0x11bd04, 0x2be540: 0x1411b8,
        0x140914: 0xe2880030,  # remote address from job+0x30
        0x140924: 0xe5d73026,  # remote state switch
        0x140a04: 0xe3a00000, 0x140a08: 0xe3a02013,
        0x140a0c: 0xe3a03001,
    })
    if app.arm_bl_target(0x1f14cc) != 0x1a71e8:
        raise ValueError('Unexpected preparation constructor')
    expect_words(app, {0x1f1434: 0xe5911008, 0x1f1440: 0x0affffe7,
                       0x1a7224: 0xe7953003, 0x1a7238: 0xe5843000})
    got = (0x1a7214 + app.word(0x1a7250) + app.word(0x1a7254)) & 0xffffffff
    if relocation_symbol(app, got) != (21, '_ZTVN10app_con_bt32CBluetoothActionDisconnectDeviceE'):
        raise ValueError('Unexpected preparation task vtable relocation')
    calls = {0x140918: 0x1d9cd0, 0x1409c8: 0x1dd2bc,
             0x140a10: 0x1dd3cc, 0x14122c: 0x1408c0}
    for site, target in calls.items():
        if stack.arm_bl_target(site) != target:
            raise ValueError('Unexpected disconnect call at %#x' % site)
    base = (0x1f1da8 + app.word(0x1f2050)) & 0xffffffff
    mode_literals = {0: 0x1f20a8, 1: 0x1f20a4, 2: 0x1f20a0,
                     3: 0x1f209c, 4: 0x1f208c}
    modes = {key: relative_string(app, base, value) for key, value in mode_literals.items()}
    if modes != {0: 'Nothing', 1: 'AndroidAuto', 2: 'Carplay', 3: 'Mirrorlink', 4: 'CarLife'}:
        raise ValueError('Unexpected smartphone mode names')
    if relative_string(app, base, 0x1f20c0) != 'updateSmartphoneMode':
        raise ValueError('Unexpected service method')
    config_base = (0x13b72c + app.word(0x13be34)) & 0xffffffff
    labels = [relative_string(app, config_base, value) for value in
              (0x13be50, 0x13be54, 0x13be5c, 0x13be60, 0x13be64,
               0x13be68, 0x13be6c, 0x13be70, 0x13be74)]
    return {
        'bluetooth_sha256': app.sha256, 'btstack_sha256': stack.sha256,
        'spi_bluetooth_state': inspect_spi_bt_state(app),
        'firmware_executed': False, 'hu_accessed': False,
        'smartphone_service': {
            'update_method': '0x1f1d88', 'modes': modes,
            'carplay_active_object': 'ActiveNonDeviceSmartphoneMode (16 bytes)',
            'carplay_preparation_policy_vtable': '0x251f58',
            'device_selection': 'unconditional true policy at 0x1f1438; other eligibility filters remain',
            'preparation_constructor': '0x1f14cc -> 0x1a71e8 (CBluetoothActionDisconnectDevice)',
            'client_count_guard': '0x1f11c8 (at most one client)',
            'client_disconnect_reset': '0x1ee790..0x1ee7a8 (mode zero via first virtual)',
        },
        'stock_lifecycle': {
            'activation': 'switchAllowHFP(false), requested accessibility=3',
            'accessibility_caveat': 'ordinary mode-3 path requests virtual +0x38(false), +0x40(true); not scan/radio off proof',
            'restoration': 'switchAllowHFP(true), applyUserSettingAccessibleMode(true)',
            'reconnect': 'any active SmartphoneMode suppresses the checked reconnect path',
            'permissions': 'non-device permission virtual returns false',
            'preparation': 'device enumeration, then service enumeration; repeat after successful child',
            'completion_warning': 'report destruction activates CURRENT mode; not proof all disconnects succeeded',
            'radio_power_off_proven': False,
            'calls': {hex(site): hex(target) for site, target in app_calls.items()},
            'labels': lifecycle_strings,
        },
        'device_disconnect': {
            'job_vtable': '0x2be528', 'state_dependent_helper': '0x1408c0',
            'calls': {hex(site): hex(target) for site, target in calls.items()},
            'not_radio_shutdown': True,
        },
        'config_switch': {'entry': '0x13b714', 'state_log_labels': labels},
        'unresolved': [
            'generated service ABI/serialization and legal client registration',
            'runtime child completion and exact profile outcomes',
            'owner thread/lifetime and asynchronous completion',
            'wireless-specific radio/scanning suppression and restoration',
            'interaction with existing stock smartphone-integration client',
        ],
        'deployable_handoff': False,
    }


DIO_HASH = 'a75b00633afd15ca55ceacbcc4ecc105c1c3f46bd2f54db07c81cec1f8160b1d'


def inspect_dio(path):
    """Verify the stock client's job/ABI seam, without invoking that ABI."""
    dio = SavedELF(path, DIO_HASH)
    expect_words(dio, {
        0x134148: 0xe351001b,  # job destination range 1..28
        0x1341d0: 0xeaffff21,  # dispatch through 0x133e5c
        0x133ed4: 0xe7939106,  # lookup destination ActiveObject
        0x133f54: 0xe5933004,  # failed dispatch deletes job through virtual destructor
        0x15fa8c: 0xe5d472ec,  # teardown-already-initiated flag
        0x15fa94: 0x1a000012,  # skip duplicate teardown
        0x15fabc: 0xe3a01001,  # restore BT mode through existing helper
        0x15fae0: 0xe5c432ec,  # flag set after request, no BT completion wait
        0x15fbbc: 0xe3a01000,  # stopAirPlay requests non-forced teardown
        0x15fbc4: 0xeaffff9f,
        0x1710ec: 0xeaffba55,  # controller job forwards teardown
        0x171c70: 0xe3a000b0,  # Bluetooth controller allocation
        0x171c88: 0xe5846044,  # owner stores BT controller at +0x44
        0x171c48: 0xe5846038,  # owner stores DIO manager at +0x38
        0x171a7c: 0xe5933004,  # controller destruction through virtual destructor
        0x171a88: 0xe5843044,  # clear owner's pointer after destruction
        0x162c40: 0xe284006c,  # job listener complete subobject +0x6c
        0x162c68: 0xe5842070,  # listener interface vptr at +0x70
        0x12abb0: 0xe2402001,  # listener lookup accepts handles 1..28
        0x12abb8: 0xe352001b,
        0x12abd0: 0xe7930100,  # current pointer from handle-indexed table
        0x12adc8: 0xe353001b,  # registration checks same range
        0x12ade0: 0x07834100,  # register only in an empty slot
        0x12ac2c: 0xe7831102,  # unregister clears matched slot
        0x15abc0: 0xe59531e0,  # stock session-state guard before command dispatch
        0x15abc4: 0xe3530000,  # no owned session -> -6740 before command comparison
        0x15abc8: 0x030e35ac,
        0x15abcc: 0x034f3fff,
        0x15abd0: 0x058d305c,
        0x15abd4: 0x0a000013,  # -> error/return path at 0x15ac28
        0x15ac40: 0xe1a00003,  # return saved status
        0x15ac44: 0xe28dd064,
        0x15ac48: 0xe8bd85f0,
        0x156ebc: 0xe59041e0,  # owned session creation rejects an existing object
        0x156ee4: 0xe3a00f47,  # allocate 0x11c-byte object, not a Boolean flag
        0x156f04: 0xe58671e0,  # retain newly constructed object
        0x156de4: 0xe5903000,  # session destruction through its virtual destructor
        0x156df0: 0xe3a03000,
        0x156df4: 0xe58531e0,  # clear pointer after destruction
        0x15ac70: 0xe28a1f76,  # constant-pool +0x1d8: disableBluetooth
        0x15ac90: 0xe28a1f7d,  # +0x1f4: deviceID
        0x15ac94: 0xe3a03020,  # extraction buffer bound
        0x15ad68: 0xe3a01000,  # enqueue enable=false
        0x15ad6c: 0xe2850f4a,  # manager's Bluetooth job proxy +0x128
        0x12aa60: 0xe5c64019,  # copy enable into job
        0x12aa64: 0xe5863008,  # copy listener handle into job
        0x12aa78: 0xea0025a9,  # enqueue via common job helper 0x134124
        0x1a3ab8: 0x12ae40,  # EnableBTInterface job executor
        0x12ae5c: 0xe284201c,  # address object at job+0x1c
        0x12ae64: 0xe5d41019,  # enable byte at job+0x19
        0x12ae68: 0xe593300c,  # listener slot +0xc
        0x1a4c0c: 0xffffff90,  # job-listener subobject at controller+0x70
        0x1a4c20: 0x1632c8,
        0x1632c8: 0xe2400070,  # thunk restores complete controller pointer
        0x1632cc: 0xeaffffff,  # -> onJob_enableBTInterface
        0x163330: 0xeaffffd0,  # -> helper 0x163278
        0x16327c: 0xe3510000,
        0x163280: 0x03a05002,  # false selects Carplay
        0x163284: 0x13a05000,  # true selects Nothing
        0x163288: 0xe1a04002,  # retain address argument
        0x1632b8: 0xe1a02005,  # selected mode to updateMode
        0x1632bc: 0xe1a03004,  # original address object
        0x1632c4: 0xeaffff24,  # -> updateMode at 0x162f5c
        0x163078: 0xe1a0100b,  # mode -> first interface argument
        0x16307c: 0xe1a02008,  # converted address -> second argument
        0x163094: 0xe5933000,  # first typed interface virtual slot
        0x163098: 0xe12fff33,
        0x16309c: 0xe2507000,  # immediate return status, NOT asynchronous completion
        0x1630a0: 0x0a000021,  # zero -> success log/return
    })
    calls = {0x133ec0: 0x112b60, 0x133f10: 0x1129a4,
             0x133f20: 0x112950, 0x133d70: 0x1129a4,
             0x15fac0: 0x15f840, 0x171c80: 0x162c04,
             0x162c54: 0x12ad94, 0x162334: 0x12aca0,
             0x16244c: 0x12aca0, 0x12acc8: 0x12abe0,
             0x15ac74: 0x1131c0, 0x15acc4: 0x112aac,
             0x156eec: 0x1129c8, 0x156efc: 0x1683c0,
             0x15ad70: 0x12aa3c, 0x15f928: 0x12aa3c,
             0x12aa4c: 0x12b0b8, 0x12ae4c: 0x12abb0, 0x163290: 0x162018,
             0x163024: 0x1316e0}
    for site, target in calls.items():
        if dio.arm_bl_target(site) != target:
            raise ValueError('Unexpected DIO handoff call at %#x' % site)
    base = (0x162f70 + 8 + dio.word(0x16324c)) & 0xffffffff
    pool = (base + dio.word(0x15ae70)) & 0xffffffff
    control_strings = {}
    for offset, expected in ((0x1d8, 'disableBluetooth'), (0x1f4, 'deviceID')):
        # CFL constant objects contain an 8-byte header and inline string bytes.
        actual = dio.string(pool + offset + 8)
        if actual != expected:
            raise ValueError('Unexpected stock session-control constant')
        control_strings[hex(pool + offset)] = actual
    labels = {}
    for at, expected in (
        (0x15fb6c, 'tearDownTheSession'),
        (0x15fbd4, 'onEvent_stopAirPlay'),
        (0x171128, 'onJob_teardownSession'),
        (0x162a90, 'createProxy'),
        (0x15ae7c, 'handleSessionControl'),
        (0x15fa2c, 'enableHUBluetoothInterface'),
        (0x163340, 'onJob_enableBTInterface'),
        (0x162070, 'getProxy'),
        (0x163270, 'updateMode'),
        (0x16326c, '[BluetoothController] %s : <BT> Mode: "%s" successfully updated. iPhone\'s MAC address: "%s"'),
    ):
        actual = relative_string(dio, base, at)
        if actual != expected:
            raise ValueError('Unexpected DIO method label at %#x' % at)
        labels[hex(at)] = actual
    return {
        'sha256': dio.sha256,
        'stock_client_candidate': 'dio_manager / CBluetoothController',
        'session_control': 'disableBluetooth + deviceID -> queued EnableBTInterface(false)',
        'control_constants': control_strings,
        'job': 'EnableBTInterface: enable byte +0x19, address object +0x1c',
        'listener_subobject': 'controller+0x70; thunk 0x1632c8',
        'mapping': {'enable_false': 'Carplay (2)', 'enable_true': 'Nothing (0)'},
        'update_method': '0x162f5c; typed interface slot 0',
        'success_means': 'immediate proxy return is zero, not profile disconnect completion',
        'session_requirement': {
            'field': 'manager+0x1e0: owned polymorphic object, not an enable flag',
            'absent_status': -6740,
            'absent_effect': 'returns before disableBluetooth comparison or BT job enqueue',
            'creation': 'allocate 0x11c bytes, construct at 0x1683c0, retain at 0x156f04',
            'destruction': 'virtual destructor then pointer cleared at 0x156df4',
            'external_receiver_satisfies_requirement': False,
        },
        'labels': labels,
        'calls': {hex(site): hex(target) for site, target in calls.items()},
        'lifecycle': {
            'owner_offsets': 'DIO manager +0x38; Bluetooth controller +0x44',
            'listener': 'registered subobject +0x6c; interface +0x70; table handles 1..28',
            'destruction': 'listener unregisters; owner clears controller pointer',
            'dispatch': 'destination ActiveObject table; mutex-protected enque; failed dispatch destroys job',
            'teardown': 'enable=true requested once per teardown flag, without BT completion wait',
            'epoch_warning': 'listener index and teardown flag are not wireless session epochs',
        },
        'runtime_client_identity_confirmed': False,
        'wire_serialization_recovered': False,
        'safe_external_invocation_implemented': False,
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('bluetooth', type=Path)
    parser.add_argument('btstack', type=Path)
    parser.add_argument('--dio', type=Path, help='Also verify saved dio_manager client seam')
    args = parser.parse_args()
    try:
        result = inspect(args.bluetooth, args.btstack)
        if args.dio is not None:
            result['stock_client'] = inspect_dio(args.dio)
    except (OSError, ValueError) as error:
        parser.exit(1, str(error) + '\n')
    print(json.dumps(result, indent=2))


if __name__ == '__main__':
    main()
