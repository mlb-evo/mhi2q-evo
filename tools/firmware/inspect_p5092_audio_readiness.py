#!/usr/bin/env python3
"""Verify saved P5092 audio-type publication and HMI readiness ACK anchors.

Offline static inspection only: no native ELF execution or head-unit access.
"""
import argparse
import json
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.inspect_p5092_comm_runtime import DynamicELF
from tools.firmware.inspect_p5092_wireless_integration import expect_words
from tools.firmware.inspect_p5092_wireless_path import SavedELF

DIO_HASH = 'a75b00633afd15ca55ceacbcc4ecc105c1c3f46bd2f54db07c81cec1f8160b1d'
AIRPLAY_HASH = '01c116b1674215daa0602d556a6d9b2eb48c2113ca294ea1f5d58787e3f656f2'
FACTORY_HASH = '768ccaa173916a9bcf07ad75ee5ad6bf433ae2bafec906f81474fbcf5761e509'


def inspect_info_audio(airplay, dio):
    """Pin /info's built-in advertisement path separately from stream prepare.

    These are saved-library implementations, not proof of runtime symbol
    binding or of whether server configuration overrides their results.
    """
    expect_words(airplay, {
        # /info: configured arrays first, platform fallback on NULL.
        0x222bc: 0xe59301d8, 0x222c8: 0x0a000254,
        0x222fc: 0xe59301d8, 0x22308: 0x0a000232,
        # Platform handles formats/latencies before delegate fallback.
        0x1ff28: 0xe1a00007, 0x1ff50: 0xe1a00007,
        0x1ff84: 0xe3560008, 0x20048: 0xe59ac01c,
        0x2006c: 0xe12fff3c,
        # Entire supported-input function: return uint64 constant 0x10.
        0x493fc: 0xe3a00010, 0x49400: 0xe3a01000,
        0x49404: 0xe12fff1e,
        # Output: input mask OR (type101 ? 0x10 : 0x8000).
        0x497d0: 0xe3570065, 0x497d8: 0x13a04902,
        0x497e0: 0x03a04010, 0x497e4: 0x13a05000,
        0x497e8: 0x03a05000, 0x497ec: 0xe1844000,
        0x497f4: 0xe1855001,
        # Latency rows: generic, main/telephony, main/speechRecognition.
        0x4b90c: 0xe3a00000, 0x4b9d8: 0xe3a00064,
        0x4baa4: 0xe3a00064,
    })
    for site, target in [(0x222c0, 0x18f58), (0x22300, 0x18f58),
                         (0x22c34, 0x1a0c8), (0x22bec, 0x1a0c8),
                         (0x1ff2c, 0x19000), (0x1ff54, 0x19b7c),
                         (0x497c8, 0x19000), (0x1ffe0, 0x1abcc),
                         (0x4b89c, 0x18cf4), (0x4b8d0, 0x18cf4),
                         (0x4b960, 0x18cf4), (0x4b994, 0x18cf4),
                         (0x4ba24, 0x18cf4), (0x4ba58, 0x18cf4)]:
        if airplay.arm_bl_target(site) != target:
            raise ValueError('Unexpected /info audio call at %#x' % site)
    platform_got = (0x1fe20 + airplay.word(0x201ac)) & 0xffffffff
    platform_keys = (platform_got + airplay.word(0x201b0)) & 0xffffffff
    for offset, key in [(732, 'audioFormats'), (812, 'audioLatencies')]:
        if airplay.string(platform_keys + offset + 8) != key:
            raise ValueError('Unexpected platform audio key')
    types_address = (platform_got + airplay.word(0x201b4)) & 0xffffffff
    if [airplay.word(types_address + i) for i in (0, 4)] != [100, 101]:
        raise ValueError('Unexpected supported stream type table')
    latency_got = (0x4b884 + airplay.word(0x4bc74)) & 0xffffffff
    variables = ['ALL_IN_LATENCY', 'ALL_OUT_LATENCY',
                 'TEL_IN_LATENCY', 'TEL_OUT_LATENCY',
                 'SPEECH_IN_LATENCY', 'SPEECH_OUT_LATENCY']
    for address, key in zip((0x4bc7c, 0x4bc80, 0x4bc88,
                             0x4bc8c, 0x4bc94, 0x4bc98), variables):
        if airplay.string((latency_got + airplay.word(address)) & 0xffffffff) != key:
            raise ValueError('Unexpected latency environment variable')
    exported = DynamicELF(airplay)
    for name, value in [('AudioSessionGetSupportedInputFormats', 0x493fc),
                        ('AudioSessionGetSupportedOutputFormats', 0x497bc),
                        ('AudioSessionCopyLatencies', 0x4b858)]:
        if exported.symbol(name)['value'] != value:
            raise ValueError('Unexpected audio session export')
    if any(s['section'] and s['name'].startswith('AudioSession')
           for s in DynamicELF(dio).symbols):
        raise ValueError('Unexpected dio AudioSession override')
    return {
        'configured_arrays_take_precedence': True,
        'fallback_formats': [
            {'type': 100, 'audioInputFormats': '0x10', 'audioOutputFormats': '0x8010'},
            {'type': 101, 'audioInputFormats': '0x10', 'audioOutputFormats': '0x10'},
        ],
        'fallback_latencies': 'generic, main telephony, main speechRecognition',
        'latency_environment_ms': variables,
        'latency_default_micros': 0,
        'hmi_readiness_gate_in_builtin_advertisement': False,
        'runtime_configuration_and_symbol_binding_verified': False,
    }


def inspect(root):
    firmware = root / 'local_logs/p5092-analysis/firmware'
    dio = SavedELF(firmware / 'dio_manager', DIO_HASH)
    airplay = SavedELF(firmware / 'libairplay.so', AIRPLAY_HASH)
    factory = SavedELF(root / 'local_logs/p5092-comm-libraries.hg55x9j0/files/'
                       'lib/factories/libdsicarplayproxy.so', FACTORY_HASH)
    expect_words(airplay, {
        # Platform setUpStreams selects main audio, then prepares the stream.
        0x1f430: 0xe2891f9a, 0x1f43c: 0x0a00008e,
        0x1f510: 0xe3500064, 0x1f514: 0x0a000068,
        0x1f6bc: 0xe59d4024, 0x1f6c0: 0xeaffffae,
        # SetAudioTypeCallback and SetAudioAvailabilityACKCallback arguments.
        0x1e2d8: 0xe5931030, 0x1e2e0: 0xe5932010,
        0x1e2f0: 0xe3012388, 0x1e2f8: 0xe5913010,
        0x1e300: 0xe5911034,
        # Stored type/callback/timeout/context fields in AudioStream.
        0x49738: 0x05802078, 0x49740: 0x05801074,
        0x49690: 0x05803084, 0x49698: 0x05801080,
        0x4969c: 0x0580207c,
        # Prepare: main audio only, publish type, wait, require result==1.
        0x4a9f4: 0xe594306c, 0x4a9f8: 0xe3530064,
        0x4a9fc: 0x1a000116, 0x4aa14: 0xe5943074,
        0x4aa20: 0xe5940070, 0x4aa24: 0xe5941078,
        0x4aa28: 0xe12fff33, 0x4aa2c: 0xe5943080,
        0x4aa48: 0xe594007c, 0x4aa4c: 0xe5941084,
        0x4aa50: 0xe12fff33, 0x4aadc: 0xe3570001,
        0x4aaec: 0x1a0000ca, 0x4b354: 0xe5870070,
    })
    expect_words(dio, {
        # Adapter slot 11 forwards int and proxy to implementation slot 13.
        0x1802dc: 0xe5903014, 0x1802ec: 0xe5933034,
        0x1802f0: 0xe12fff33, 0x167bd8: 0xe59600e8,
        0x167bdc: 0xe1a01004,
        # Positive ACK signals the same event used by the wait callback.
        0x15735c: 0xe3540000, 0x157360: 0xda000003,
        0x157364: 0xe2860f5e, 0x157400: 0xe2850f5e,
        0x157408: 0xe3a02000, 0x1763bc: 0xe5c52001,
        0x1763d4: 0xe2850008,
    })
    expect_words(factory, {
        # COMM method 42 dispatch-table branch; deserialize int then slot 11.
        0x79a4: 0xe2483001, 0x79ac: 0x908ff103,
        0x7a58: 0xea0000a6, 0x7d08: 0xe593302c,
        0x7d0c: 0xe12fff33, 0x7d1c: 0x0a000466,
        0x8f60: 0xe59d1404, 0x8f6c: 0xe593302c,
        0x8f70: 0xe12fff33,
    })
    calls = [(airplay, 0x2795c, 0x1b250),
             (airplay, 0x1f644, 0x1dfe8),
             (airplay, 0x1e2e4, 0x1b778),
             (airplay, 0x1e308, 0x199d8),
             (airplay, 0x1e778, 0x1ab0c),
             (dio, 0x1763d8, 0x1126bc)]
    for elf, site, target in calls:
        if elf.arm_bl_target(site) != target:
            raise ValueError('Unexpected audio call at %#x' % site)
    dynamic = DynamicELF(dio)
    vtable = dynamic.symbol('_ZTVN3dio15CDSICarplayImplE')['value']
    if (dio.word(0x1a5bb0 + 11 * 4) != 0x1802dc or
            dynamic.relocated_word(vtable + 8 + 13 * 4) != 0x167b80):
        raise ValueError('Audio ACK adapter/implementation slot mismatch')
    dynamic = DynamicELF(factory)
    if dynamic.relocated_word(0x12488 + 56) != 0xfae8:
        raise ValueError('updateMainAudioType typed reply slot mismatch')
    # CFL constant strings have inline ASCII at +8 in this saved library.
    base = (0x1f1ac + airplay.word(0x1f4f4) + airplay.word(0x1f4fc)) & 0xffffffff
    if airplay.string(base + 616 + 8) != 'setUpStreams':
        raise ValueError('Unexpected platform setup command')
    role_base = (0x4b128 + airplay.word(0x4b230) + airplay.word(0x4b240)) & 0xffffffff
    roles = [(144, 'telephony', 3), (164, 'speechRecognition', 4),
             (192, 'spokenAudio', 4), (248, 'alert', 2),
             (212, 'media', 1), (228, 'measurement', 5)]
    # Pin the return instructions independently of strings/our DSI enums.
    expect_words(airplay, {0x4b17c: 0x03a00003, 0x4b1a4: 0xe3a00004,
                          0x4b1c0: 0x0afffff7, 0x4b1d8: 0x03a00002,
                          0x4b1f4: 0x03a00001, 0x4b210: 0x03a00005,
                          0x4b214: 0x13a00000})
    for offset, role, _ in roles:
        if airplay.string(role_base + offset + 8) != role:
            raise ValueError('Unexpected stock audio role')
    return {
        'mode': 'offline_static_only',
        'sha256': {'dio': dio.sha256, 'airplay': airplay.sha256,
                   'factory': factory.sha256},
        'publication_trigger': 'main audio preparation during setUpStreams',
        'stock_wait_timeout_ms': 5000,
        'stock_wait_success_result': 1,
        'ack': {'comm_method': 42, 'adapter_slot': 11,
                'signature': 'void(self, int audio_type, const proxy*)'},
        'publication': {'comm_method': 44, 'typed_reply_slot': 14,
                        'attribute': 12},
        'stock_private_role_enum': {role: value for _, role, value in roles},
        'unknown_role_private_enum': 0,
        'dsi_role_enum_is_distinct': True,
        'proves_phone_route_selection': False,
        'runtime_output_verified': False,
        'info_audio': inspect_info_audio(airplay, dio),
    }


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--root', type=Path, default=Path(__file__).resolve().parents[2])
    args = parser.parse_args()
    try:
        print(json.dumps(inspect(args.root), indent=2))
    except (ValueError, OSError) as error:
        raise SystemExit(str(error)) from error
