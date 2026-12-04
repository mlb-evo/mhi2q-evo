#!/usr/bin/env python3
"""Audit saved P5092 media lifecycle boundaries. No HU access or ELF execution."""
import argparse
import json
from pathlib import Path

# Support both direct execution and package imports from outside the checkout.
import sys
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.inspect_p5092_wireless_integration import AIRPLAY_HASH, expect_words, setup_route

# ELF virtual addresses, not runtime addresses. Verified ARM32 instructions.
WORDS = {
    0x2971c: 0xe1a05001, 0x29720: 0xe1a09000, 0x29724: 0xe5916000,
    0x2978c: 0xe584600c, 0x29790: 0xe5843050,
    0x297ec: 0xe5d5203d, 0x29800: 0xe5c422bd, 0x299c8: 0xe5894000,
    0x252b4: 0xe59a32c4, 0x252c0: 0xba00003e,
    0x25300: 0xe28a0d0b, 0x25304: 0xe59d10cc,
    0x2586c: 0xe59ac024, 0x25880: 0xe59ae014, 0x2589c: 0xe12fff3c,
    0x1fde8: 0xe5853010, 0x1fdf0: 0xe5835000,
    0x49418: 0xe12fff1e,  # AudioSessionSetEventHandler: immediate return
    0x85d90: 0xe5840038, 0x84dcc: 0xe5940038,
    0x84ddc: 0xe5933014, 0x84de0: 0xe12fff33,
}
CALLS = {
    0x29770: (0x1a56c, 'AirPlayReceiverServerGetDispatchQueue'),
    0x29778: (0x18bb0, 'dispatch_retain'),
    0x29780: (0x193c0, 'CFRetain'),
    0x29820: (0x1ac08, 'AirPlayReceiverSessionScreen_Create'),
    0x29910: (0x1a95c, 'AirPlayReceiverSessionPlatformInitialize'),
    0x29a50: (0x19558, 'CFRelease'),
    0x252e0: (0x19714, 'SocketAccept'),
    0x25308: (0x19804, 'HTTPClientCreateWithSocket'),
    0x25860: (0x1b250, 'AirPlayReceiverSessionPlatformControl'),
    0x2795c: (0x1b250, 'AirPlayReceiverSessionPlatformControl'),
    0x26bdc: (0x1b250, 'AirPlayReceiverSessionPlatformControl'),
    0x1fdf4: (0x1a7b8, 'AudioSessionSetEventHandler'),
    0x85d88: (0x1a770, 'IVideoAbstraction::createVideoImpl'),
    0x85f64: (0x19db0, 'dio::OmxVideoImpl::OmxVideoImpl'),
    0x4ab70: (0x1b6e8, 'CAudioDriverIFFactory::create'),
    0x4ad40: (0x1b6e8, 'CAudioDriverIFFactory::create'),
    0x4b028: (0x1b6e8, 'CAudioDriverIFFactory::create'),
    0x4a7bc: (0x18e14, 'CAudioOutputThread::create'),
    0x4a854: (0x1a7f4, 'CAudioInputThread::create'),
}


def delegate_copy(elf, address, destination, tail):
    """Validate the complete straight-line ARM delegate copy, including size."""
    expected = [0xe52d4004, 0xe1a04001, 0xe280c000 | destination]
    expected += [0xe8b4000f, 0xe8ac000f] * 3
    expected += [0xe8940000 | ((1 << tail) - 1),
                 0xe88c0000 | ((1 << tail) - 1), 0xe8bd0010, 0xe12fff1e]
    expect_words(elf, {address + 4*i: word for i, word in enumerate(expected)})
    return {'destination_offset': hex(destination), 'bytes_copied': (12 + tail)*4}


def audio_routes(elf):
    # Full get_audio_path(int) branch body in this pinned ELF. These enum
    # numbers are private stock ABI, not network audioType identifiers.
    words = [0xe59f3034, 0xe3500003, 0xe08f3003, 0x0a000004,
             0xe3500004, 0x0a000005, 0xe59f0020, 0xe0830000,
             0xe12fff1e, 0xe59f0018, 0xe0830000, 0xe12fff1e,
             0xe59f0010, 0xe0830000, 0xe12fff1e]
    expect_words(elf, {0x49398 + 4*i: w for i, w in enumerate(words)})
    base = (0x493a8 + elf.word(0x493d4)) & 0xffffffff
    expected = {'default': (0x493d8, 'mpl5_dio_ent'),
                'private_enum_3': (0x493dc, 'tel2_dio_phone'),
                'private_enum_4': (0x493e0, 'ann4_dio_voice'),
                'alternate_output_literal': (0x4ae88, 'ann3_dio_ann'),
                'microphone_literal': (0x4aecc, 'mic2_dio')}
    paths = {}
    for name, (literal, text) in expected.items():
        address = (base + elf.word(literal)) & 0xffffffff
        if elf.string(address) != text:
            raise ValueError('Unexpected audio path: ' + name)
        paths[name] = {'path': text, 'address': hex(address)}
    return {'get_audio_path': '0x49398', 'paths': paths,
            'network_audioType_mapping_verified': False,
            'driver_open_and_focus_ownership_verified': False}


def inspect(binary):
    elf = SavedELF(binary, AIRPLAY_HASH)
    expect_words(elf, WORDS)
    for address, (target, _) in CALLS.items():
        if elf.arm_bl_target(address) != target:
            raise ValueError('Unexpected media call at %#x' % address)
    return {
        'sha256': elf.sha256,
        'mode': 'offline_static_only',
        'session_create': {
            'entry': '0x29710', 'r0': 'output session pointer',
            'r1': 'parameter block; NOT a server pointer',
            'required_parameter_0': 'retained AirPlay server with dispatch queue',
            'minimum_observed_parameter_extent': '0x3e (not a proven sizeof)',
        },
        'session_delegate': delegate_copy(elf, 0x22e3c, 0x14, 2),
        'server_delegate': delegate_copy(elf, 0x201e4, 0x10, 3),
        'stream_routes': [setup_route(elf, t) for t in (100, 101, 110, 111, 130)],
        'verified_calls': [{'callsite': hex(a), 'plt': hex(t), 'callee': name}
                           for a, (t, name) in CALLS.items()],
        'event_ownership': 'SessionStart accepts session+0x2c4 listener and creates HTTP client at +0x2c0',
        'platform_initialize': 'allocates session platform state; AudioSessionSetEventHandler is a no-op in this ELF',
        'video_backend': 'ScreenStreamCreate -> IVideoAbstraction factory -> dio::OmxVideoImpl',
        'audio_backend': 'AudioStreamPrepare -> CAudioDriverIFFactory; Start creates input/output threads',
        'audio_routes': audio_routes(elf),
        'runtime_adapter_ready': False,
        'unresolved': [
            'Server/delegate lifecycle and SI resource ownership in the hosting process',
            'Complete create/start parameter ABI and dispatch-thread requirements',
            'Modern network media security versus stock screen/audio security',
            'Event transport bridge: encrypted external channel versus stock HTTP client',
            'Main display, audio focus, microphone, teardown and callback cancellation',
        ],
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('binary', type=Path)
    parser.add_argument('--output', type=Path)
    args = parser.parse_args()
    result = json.dumps(inspect(args.binary), indent=2) + '\n'
    if args.output:
        args.output.write_text(result)
        print('P5092 media lifecycle static checks passed; runtime adapter is not implemented.')
    else:
        print(result, end='')


if __name__ == '__main__':
    try:
        main()
    except (ValueError, OSError) as error:
        raise SystemExit(str(error)) from error
