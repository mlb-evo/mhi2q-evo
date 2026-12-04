#!/usr/bin/env python3
"""Check P5092 wireless integration boundaries offline, without executing ELF."""
import argparse
import json
from pathlib import Path

# Support both direct execution and package imports from outside the checkout.
import sys
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.inspect_p5092_si_context import SI_HASH
from tools.firmware.inspect_p5092_wireless_path import SavedELF, FILES


AIRPLAY_HASH = '01c116b1674215daa0602d556a6d9b2eb48c2113ca294ea1f5d58787e3f656f2'
BT_PROXY_HASH = 'b720ef292552ed2575e82e606654c734552c9854488730a6b31a5850340555d5'
BT_STACK_HASH = 'bd0068b7323859637154d7d1badeadcd388bafd9e1011cfe640cd7b19cf43255'
BLUETOOTH_HASH = 'cf8c40f12892d3c4b06e18b46fee73536281c08f491ef85f0db1ce2f81e995e7'


def expect_words(elf, pairs):
    for address, expected in pairs.items():
        if elf.word(address) != expected:
            raise ValueError('Unexpected instruction/data at %#x' % address)


def setup_route(elf, stream_type):
    """Interpret only the verified core SETUP stream-type decision block."""
    if not 0 <= stream_type <= 0xffffffff:
        raise ValueError('Stream type must fit an unsigned word')
    pc = 0x27568
    comparison = None
    boundaries = {0x27510: 'unhandled_core_stream',
                  0x27614: 'audio_setup', 0x27584: 'screen_setup'}
    trace = []
    for _ in range(12):
        trace.append(hex(pc))
        if pc in boundaries:
            return {'type': stream_type, 'route': boundaries[pc], 'trace': trace}
        word = elf.word(pc)
        if word & 0xffffff00 == 0xe3500000:  # CMP r0, small immediate
            comparison = word & 0xff
        elif word == 0xe1a06000:  # MOV r6, r0; no flags changed
            pass
        elif word & 0x0f000000 == 0x0a000000:
            if comparison is None:
                raise ValueError('Branch without comparison')
            condition = word >> 28
            decisions = {1: stream_type != comparison,
                         3: stream_type < comparison,
                         9: stream_type <= comparison}
            if condition not in decisions:
                raise ValueError('Unexpected branch condition')
            if decisions[condition]:
                displacement = word & 0xffffff
                if displacement & 0x800000:
                    displacement -= 0x1000000
                pc += 8 + 4 * displacement
                continue
        else:
            raise ValueError('Unsupported instruction at %#x' % pc)
        pc += 4
    raise ValueError('Decision block did not terminate')


def inspect(root, bt_root=None):
    si = SavedELF(root / 'eso/bin/apps/smartphone_integrator', SI_HASH)
    airplay = SavedELF(root / 'eso/lib/libairplay.so', AIRPLAY_HASH)
    dio = SavedELF(root / FILES['dio'][0], FILES['dio'][1])
    expect_words(si, {0x1c1294: 0x165620, 0x165620: 0xe24000fc,
                      0x165624: 0xeaffffff, 0x165628: 0xe5d0311d,
                      0x165634: 0xe2801e1f, 0x165640: 0xea007808,
                      0x165664: 0xeafffff2})
    if si.string(0x1b575c) != 'updateDiscoveredDevices':
        raise ValueError('Unexpected DSI method name')
    expect_words(airplay, {0x27568: 0xe3500064, 0x27570: 0x3affffe6,
                           0x27574: 0xe3500065, 0x27578: 0x9a000025,
                           0x2757c: 0xe350006e, 0x27580: 0x1affffe2,
                           0x1f508: 0xe350006e, 0x1f510: 0xe3500064,
                           0x1f570: 0xe3500065, 0x1f578: 0x1affffe2})
    routes = [setup_route(airplay, value) for value in (99, 100, 101, 110, 111, 130)]
    expected = ['unhandled_core_stream', 'audio_setup', 'audio_setup',
                'screen_setup', 'unhandled_core_stream', 'unhandled_core_stream']
    if [item['route'] for item in routes] != expected:
        raise ValueError('Unexpected stream routing')
    for address, target in {0x284cc: 0x19960, 0x284e8: 0x1aec0,
                            0x28524: 0x190e4, 0x28580: 0x19e28}.items():
        if airplay.arm_bl_target(address) != target:
            raise ValueError('Unexpected event command call at %#x' % address)
    for address, value in {0x9fdd8: 'POST', 0x9fde0: '/command',
                           0x9fdec: 'RTSP/1.0',
                           0x9fdf8: 'application/x-apple-binary-plist'}.items():
        if airplay.string(address) != value:
            raise ValueError('Unexpected event command constant')
    post_suffixes = {0xa172c: '/auth-setup', 0x9fde0: '/command',
                     0xa175c: '/diag-info', 0xa1558: '/feedback', 0xa1724: '/info'}
    for address, value in post_suffixes.items():
        if airplay.string(address) != value:
            raise ValueError('Unexpected POST route suffix')
    expect_words(airplay, {0x3113c: 0x1a0000a1, 0x313e0: 0x1a000008,
                           0x31420: 0x0afffc21, 0x3143c: 0x1affff8b,
                           0x31288: 0x13a02f65, 0x31290: 0x1afffcde})
    for address in (0x31134, 0x313d8, 0x31418, 0x31434, 0x31280):
        if airplay.arm_bl_target(address) != 0x19024:
            raise ValueError('Unexpected POST suffix comparator')
    # Follow the event socket into the stock HTTP client's actual output path.
    for address, target in {0x27d6c: 0x19a8c, 0x252e0: 0x19714,
                            0x25308: 0x19804, 0x6a1e4: 0x19b64,
                            0x69bb0: 0x19444, 0x7d230: 0x1ab6c}.items():
        if airplay.arm_bl_target(address) != target:
            raise ValueError('Unexpected event socket call at %#x' % address)
    expect_words(airplay, {0x25300: 0xe28a0d0b, 0x6a1f4: 0x05835024,
                           0x69ba0: 0xe5940024, 0x27d64: 0xe288cfb1})
    # These are inline CFL constant strings (8-byte header), not guessed keys.
    property_strings = {0x9defc: 'playing', 0x9df0c: 'sourceVersion',
                        0x9df24: '210.81', 0x9d728: 'audioFormats',
                        0x9d778: 'audioLatencies', 0x9d790: 'statusFlags'}
    for address, value in property_strings.items():
        if airplay.string(address+8) != value:
            raise ValueError('Unexpected receiver property constant')
    expect_words(airplay, {0x20418: 0xe2891020, 0x20428: 0xe5d63160,
                          0x2047c: 0xe2891030, 0x2048c: 0xe2890048,
                          0x20494: 0xe2890048, 0x1fe28: 0xe2871fb7,
                          0x1ffcc: 0xe2871fcb, 0x20034: 0xe2871fd1,
                          0x20048: 0xe59ac01c, 0x20054: 0xe59ae010,
                          0x2006c: 0xe12fff3c, 0x200d0: 0xe30e35c6,
                          0x200d8: 0xe34f3fff})
    if airplay.arm_bl_target(0x204b4) != 0x1a0c8:
        raise ValueError('Unexpected receiver property fallback')
    for address,target in {0x15c508:0x1131f0,0x15c6b4:0x1129e0,
                           0x1586dc:0x123c14,0x1586e8:0x157444}.items():
        if dio.arm_bl_target(address)!=target:
            raise ValueError('Unexpected receiver owner callback route')
    expect_words(dio,{0x15c614:0xe58d1058,0x158704:0xe59441f0,
                      0x157444:0xe2800e19})
    owner_keys = {0x195f00:'model',0x195f38:'manufacturer',0x195f50:'bluetoothIDs',
                  0x195f68:'rightHandDrive',0x195f8c:'nightMode',0x195fa0:'oemIconVisible',
                  0x195fb8:'oemIcon',0x195fc8:'oemIconLabel',0x195fe0:'limitedUIElements',
                  0x195ffc:'limitedUI'}
    for address,name in owner_keys.items():
        if dio.string(address+8)!=name:raise ValueError('Unexpected owner property')
    expect_words(dio,{0x1a30f0:0x1225ac,0x1a49e0:0xffffff54,
                      0x1a49f8:0x160a10,0x122660:0xe5933010,
                      0x160a7c:0xe58401f0,0x16a990:0xe5932044,
                      0x16a99c:0xe5932048,0x16a9a8:0xe5922000})
    for address,target in {0x176614:0x112ce0,0x160a78:0x15fe0c,
                           0x15bf30:0x157450,0x16a9cc:0x15a748,
                           0x16a9d8:0x157450,0x16a9b8:0x1564d4}.items():
        if dio.arm_bl_target(address)!=target:raise ValueError('Unexpected owner lifecycle')
    if dio.string(0x198358)!='setBluetoothMACAddrs' or dio.string(0x1983ec)!='queryBTAvailableInterfaces':
        raise ValueError('Unexpected Bluetooth address lifecycle')
    result = {'si_sha256': si.sha256, 'airplay_sha256': airplay.sha256,
              'device_updated': {'listener_slot': '0x1c1294',
                                 'handler': '0x165628',
                                 'dsi_update': '0x183668'},
              'stock_core_setup_routes': routes,
              'outbound_event_command': 'AirPlayReceiverSessionSendCommand@0x28460',
              'stock_post_suffixes': list(post_suffixes.values()),
              'unmatched_post_status': 404,
              'receiver_property_route': {
                  'core_keys': ['playing', 'sourceVersion'],
                  'source_version': '210.81',
                  'platform_keys': ['audioFormats', 'audioLatencies', 'statusFlags'],
                  'other_keys': 'delegate at server+0x1c, context server+0x10',
                  'no_delegate_status': -6714,
                  'owner': 'dio_manager',
                  'delegate_callback': 'CDIOManager::s_serverCopyPropertyCallback@0x158680',
                  'owner_result_offset': '0x1f0',
                  'owner_status_offset': '0x1f4',
                  'owner_keys':list(owner_keys.values()),
                  'owner_consumer':'0x160a18 -> 0x15fe0c',
                  'callback_wait':'condition wait, timeout argument -1',
                  'public_pairing_key':'not handled by the stock owner callback'},
              'receiver_launch':{
                  'start_service':'0x16a7bc',
                  'address_list':'input+0x44, or queryBTAvailableInterfaces',
                  'start_thread':'startAirPlayCommPlugin@0x157450',
                  'wireless_launch_proven':False},
              'event_socket_path': {
                  'listener_fd_offset': '0x2c4',
                  'http_client_offset': '0x2c0',
                  'accept_call': '0x252e0',
                  'http_write_call': '0x69bb0',
                  'writev_call': '0x7d230',
                  'stock_output': 'HTTP over accepted TCP socket; no crypto transform in traced path'},
              'scope': 'Stock static core routing, not installed-hook or iPhone compatibility proof'}
    if bt_root is not None:
        bluetooth = SavedELF(root / 'eso/bin/apps/bluetooth', BLUETOOTH_HASH)
        proxy = SavedELF(bt_root / 'eso/lib/factories/libasimmxconnectivity_bluetooth_iapproxy.so',
                         BT_PROXY_HASH)
        stack = SavedELF(bt_root / 'eso/bin/apps/btstack', BT_STACK_HASH)
        expect_words(proxy, {0x607c: 0xe3580003})
        for address, value in {0x233e30: 'iapEnabled',
                               0x235e2c: 'bluetooth.enableIap',
                               0x24f65c: 'connectivity',
                               0x24f66c: './config/',
                               0x23d04c: 'SERVICETYPE_IAP2'}.items():
            if bluetooth.string(address) != value:
                raise ValueError('Unexpected Bluetooth configuration constant')
        expect_words(bluetooth, {0x148230: 0xe2800f6a,
                                 0x12304c: 0xe3a01901,
                                 0x123ed0: 0x0a000034,
                                 0x1249e0: 0xe3510101})
        for address, target in {0x12302c: 0x148230, 0x123fb0: 0x148230,
                                0x1249f4: 0x148230,
                                0x21d4b0: 0x2180bc,
                                0x123054: 0x118818}.items():
            if bluetooth.arm_bl_target(address) != target:
                raise ValueError('Unexpected Bluetooth config consumer')
        expect_words(stack, {0x11f914: 0xe3a0a000, 0x11f918: 0xe58da010,
                             0x11f924: 0x0a000017, 0x11f93c: 0xe3500000,
                             0x11f940: 0x1a000001, 0x11f9a8: 0xe59d2010,
                             0x11f9b0: 0xe3520000, 0x11f9b4: 0xe1a01002,
                             0x11f9bc: 0x13a01002})
        service_constructors = {0x12c87c: 0x199900, 0x12c8ac: 0x199900,
                                0x12c8d8: 0x1bfc30, 0x12c908: 0x1bfc30,
                                0x12c934: 0x1b5c40, 0x12c960: 0x18fbd0,
                                0x12c98c: 0x18fbd0, 0x12c9b8: 0x12e958,
                                0x12c9cc: 0x15693c}
        for address, target in service_constructors.items():
            if stack.arm_bl_target(address) != target:
                raise ValueError('Unexpected initial Bluetooth service constructor')
        for address in (0x12c894, 0x12c8c4, 0x12c8f4, 0x12c920, 0x12c94c,
                        0x12c978, 0x12c9a4, 0x12c9c8, 0x12c9dc):
            if stack.arm_bl_target(address) != 0x11d250:
                raise ValueError('Unexpected Bluetooth service list insertion')
        for address, target in {0x277be4: 0x27a2ac, 0x277c08: 0x203728,
                                0x277c10: 0x27a220, 0x24de2c: 0x277b98,
                                0x246630: 0x277b98, 0x24e220: 0x2772dc,
                                0x277474: 0x1cca50}.items():
            if stack.arm_bl_target(address) != target:
                raise ValueError('Unexpected internal RFCOMM call')
        expect_words(stack, {0x277bac: 0xe5943008, 0x277bc0: 0xe1d420bc,
                             0x2037d0: 0xe3550006, 0x24e1fc: 0xe1d520b8,
                             0x24e200: 0xe595100c, 0x277410: 0xe5973008,
                             0x277470: 0xe5875014})
        if proxy.string(0xa5bc) != 'asi.connectivity.bluetooth.iap.IapDeviceServices':
            raise ValueError('Unexpected Bluetooth RPC service')
        result['bluetooth'] = {'proxy_sha256': proxy.sha256, 'stack_sha256': stack.sha256,
                               'application_sha256': bluetooth.sha256,
                               'iap_config': 'bluetooth.enableIap',
                               'config_provider': {
                                   'namespace': 'connectivity',
                                   'relative_directory': './config/',
                                   'runtime_effective_value': 'not_observed'},
                               'iap_service_enum': '0x40000000',
                               'connectable_request_service': '0x4000',
                               'connectable_success_proves_matching_handler': False,
                               'initial_service_objects': ['MAP', 'MAP', 'Addressbook',
                                   'Addressbook', 'OPP', 'Handsfree', 'Handsfree', 'SAP', 'A2DP'],
                               'runtime_dynamic_registration_excluded': False,
                               'internal_rfcomm': {
                                   'register_wrapper': '0x277b98',
                                   'register_core': '0x203728',
                                   'send_packet_candidate': '0x277378',
                                   'receive_callback_example': '0x24e0b4',
                                   'external_byte_stream_api_proven': False},
                               'request_dispatch_method': 3,
                               'raw_rfcomm_api_established': False}
    return result


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('root', type=Path, help='Saved HU files root')
    parser.add_argument('--bt-root', type=Path, help='Extracted firmware files root')
    args = parser.parse_args()
    print(json.dumps(inspect(args.root, args.bt_root), indent=2))
