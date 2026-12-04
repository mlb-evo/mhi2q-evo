#!/usr/bin/env python3
"""Offline evidence for iAP2 phone fields, DSI layouts and the Power consumer.

Uses pinned saved ELF only. No SSH, probes, or on-unit acceptance claims.
"""
import argparse
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.inspect_p5092_comm_runtime import DynamicELF


def check_words(elf, expected):
    for address, word in expected.items():
        if elf.word(address) != word:
            raise ValueError('Phone contract mismatch at %#x' % address)


def inspect(root):
    vfs = SavedELF(root / 'local_logs/wireless-visit.hjhiu93v/files/'
                   'mnt/app/armle/usr/lib/cinemo/libNmeVfs.so',
                   '7cb704189842a03e07cc1360813eda0e9175150df85facc65d6bac5427726fad')
    dio = SavedELF(root / 'local_logs/p5092-analysis/firmware/dio_manager',
                   'a75b00633afd15ca55ceacbcc4ecc105c1c3f46bd2f54db07c81cec1f8160b1d')
    proxy = SavedELF(root / 'local_logs/p5092-comm-libraries.hg55x9j0/files/'
                     'lib/factories/libdsicarplayproxy.so',
                     '768ccaa173916a9bcf07ad75ee5ad6bf433ae2bafec906f81474fbcf5761e509')
    # Independently verify dispatch IDs/targets, not names inferred from addresses.
    check_words(vfs, {0xe4ba4: 0xe30a2e01, 0xe4be0: 0xe3042155,
                      0xe4bec: 0xe3042158})
    for call, target in {0xe4c04: 0xf827c, 0xe4d70: 0xf78ac,
                         0xe4e28: 0xf86e0}.items():
        if vfs.arm_bl_target(call) != target:
            raise ValueError('iAP2 phone dispatcher mismatch')
    # Call tags 0..11, one-byte status/direction/reason; Power tags 0..6,
    # tag6 reads uint16 BE (not an uint8 percentage).
    check_words(vfs, {0xf8808: 0xe35c000b, 0xf8a4c: 0xe3540001,
                      0xf8a28: 0xe3540001, 0xf8934: 0xe3540001,
                      0xf79dc: 0xe3560006, 0xf7b34: 0xe3570002,
                      0xf7b5c: 0xe3570001, 0xf7b80: 0xe3570001})
    dynamic = DynamicELF(proxy)
    for slot, address in {4: 0xc824, 5: 0xcae0, 6: 0xcda8, 7: 0xd064, 8: 0xfe20, 9: 0x1052c}.items():
        if dynamic.relocated_word(0x12488 + slot * 4) != address:
            raise ValueError('Typed phone reply slot mismatch')
    # Telephony scalars +0/+4/+8, carrier SharedPtr +12. Calls strings
    # +0/+12/+32, status +24/direction +28, array element SharedPtr stride12.
    check_words(proxy, {0x2f50: 0xe5911000, 0x3014: 0xe5951008,
                        0x3030: 0xe285100c, 0x39ec: 0xe5951018,
                        0x3a1c: 0xe595101c, 0x3a38: 0xe2851020,
                        0xb918: 0xe285500c})
    # Now Playing dispatch and nested Media/Playback group parsers.
    check_words(vfs, {0xe4aec: 0xe3052001, 0xe0ac8: 0xe353001b})
    for call, target in {0xe4db8: 0xe1e00, 0xe1f84: 0xe09f4,
                         0xe2094: 0xdac44}.items():
        if vfs.arm_bl_target(call) != target:
            raise ValueError('Now Playing group dispatcher mismatch')
    # Native packet IDs 24/25/26 independently match the saved Java reply
    # service's NowPlayingData/PlaybackState/Playposition branches.
    check_words(proxy, {0xce54: 0xe3a02018, 0xd0dc: 0xe3a02019,
                        0xfecc: 0xe3a0201a,
                        0x3aec: 0xe596100c, 0x3b14: 0xe5962010,
                        0x3b94: 0xe286101c, 0x3ba8: 0xe2861028,
                        0x3bbc: 0xe2861034, 0x2fd0: 0xe5911000,
                        0x2ff4: 0xe5951004})
    for call, target in {0xdac0: 0x3a54, 0xdee0: 0x2fbc}.items():
        if proxy.arm_bl_target(call) != target:
            raise ValueError('Now Playing struct serializer mismatch')
    # CoverArtUrl: packet21, optional ResourceLocator serializer, id int32+0,
    # URL SharedPtr+4 (control+4/pointer+8). Independently matches Java branch21.
    check_words(proxy, {0x105a4: 0xe3a02015, 0x3824: 0xe5911000,
                         0x3848: 0xe5962004, 0x385c: 0xe5962008,
                         0xb56c: 0xe5961008})
    if proxy.arm_bl_target(0xb554) != 0x3810:
        raise ValueError('CoverArt ResourceLocator serializer mismatch')
    # DIO converts modern call status 4->active1,5->held2,1/2/3->connecting3,
    # 6->disconnected0. It does not forward numeric status unchanged.
    check_words(dio, {0x178b60: 0xe3530006, 0x178b70: 0xe3530004,
                      0x178b74: 0x03a02001, 0x178b7c: 0xe3530005,
                      0x178b80: 0x03a02002, 0x178c18: 0xe3a02003,
                      0x178b98: 0xe3a02000})
    # Power callback +0x2c thunk -> body: trace only, returns zero. There
    # is no external call after the optional log, unlike the phone callbacks.
    check_words(dio, {0x17848c: 0xe240002c, 0x17854c: 0xe3a00000,
                      0x178550: 0xe28dd01c, 0x178554: 0xe8bd80f0})
    if dio.arm_bl_target(0x178548) != 0x1130ac:
        raise ValueError('Stock Power trace callback mismatch')
    print('P5092 phone: pinned iAP2 dispatch/widths, typed reply slots, nested '
          'SharedPtr layouts, music slots/serializers, call enum conversion and trace-only Power callback PASS')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('root', nargs='?', type=Path,
                        default=Path(__file__).resolve().parents[2])
    inspect(parser.parse_args().root)
