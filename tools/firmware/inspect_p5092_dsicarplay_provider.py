#!/usr/bin/env python3
"""Verify the provider's exported ABI and reply slots from saved P5092 ELF.

No head-unit access. This checks pinned symbols/layout evidence, not live COMM
registration, callback lifetimes or broker/HMI acceptance.
"""
import argparse
import hashlib
from pathlib import Path
import re
import struct
import sys
import zlib
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.inspect_p5092_comm_runtime import DynamicELF
from tools.firmware.inspect_p5092_loader import plt_import

# Cross-checked with P5092-lsd.jar DSICarplayProxy bytecode. Slot, wrapper,
# implementation, decoder call, COMM method, DSI request type are distinct.
STARTUP_RPCS = {
    'startService': (0, 0x1801a8, 0x16a7bc, 0x7ce0, 46, 1000),
    'postButtonEvent': (1, 0x1801c4, 0x167f2c, 0x8990, 4, 1002),
    'postRotaryEvent': (3, 0x1801fc, 0x167ec0, 0x8218, 6, 1004),
    'requestUI': (8, 0x180288, 0x167d58, 0x8540, 11, 1006),
    'requestNightMode': (9, 0x1802a4, 0x167cbc, 0x862c, 10, 1011),
    'requestSIRIAction': (10, 0x1802c0, 0x167bfc, 0x7fec, 34, 1012),
    'requestUI2': (12, 0x1802f8, 0x16ac20, 0x7b74, 47, 1015),
}
# Direct add r1,r7,#offset instructions in native config decoder 0x5168.
CONFIG_SCALAR_READS = {
    'screenResolution': (0x5204, 0x18),
    'xResolution': (0x53b4, 0x1c),
    'yResolution': (0x53d4, 0x20),
    'xOffset': (0x53f4, 0x24),
    'yOffset': (0x5414, 0x28),
    'displayName': (0x5430, 0x2c),
    'useRightHandDrive': (0x5448, 0x38),
    'touchpadXResolution': (0x5468, 0x3c),
    'touchpadYResolution': (0x5488, 0x40),
    'startInNightMode': (0x54e8, 0x50),
    'physicalDisplayHeight': (0x5508, 0x54),
    'physicalDisplayWidth': (0x5528, 0x58),
    'inputFeatures': (0x5544, 0x5c),
}


def verify_startup(dio, factory):
    dynamic = DynamicELF(dio)
    owner = dynamic.symbol('_ZTVN3dio15CDSICarplayImplE')['value'] + 8
    for name, (slot, wrapper, implementation, call, _, _) in STARTUP_RPCS.items():
        if dio.word(0x1a5bb0 + slot * 4) != wrapper:
            raise ValueError('Startup adapter mismatch: ' + name)
        if dynamic.relocated_word(owner + (slot + 2) * 4) != implementation:
            raise ValueError('Startup implementation mismatch: ' + name)
        if factory.word(call) != (0xe12fff3c if name == 'postButtonEvent' else 0xe12fff33):
            raise ValueError('Startup decoder call mismatch: ' + name)
    for name, (address, offset) in CONFIG_SCALAR_READS.items():
        if factory.word(address) != 0xe2871000 | offset:
            raise ValueError('ServiceConfiguration field mismatch: ' + name)
    # Allocation and SharedPtr placements: initialAppState +0, resources +12,
    # Bluetooth identities +68; strings/arrays are owned native objects.
    for address, word in {0x9144: 0xe3a00060, 0x9180: 0xe1a00009,
                          0x91ac: 0xe289000c, 0x920c: 0xe2890044,
                          0x91e8: 0xe5c98038, 0x9220: 0xe5c98050}.items():
        if factory.word(address) != word:
            raise ValueError('ServiceConfiguration construction mismatch')


def verify_request_siri(root):
    dio = SavedELF(root / 'local_logs/p5092-analysis/firmware/dio_manager',
                   'a75b00633afd15ca55ceacbcc4ecc105c1c3f46bd2f54db07c81cec1f8160b1d')
    # Java SiriAction 0 PREWARM / 1 START / 2 STOP maps to AirPlay 1 / 2 / 3.
    for i, value in enumerate((1, 2, 3)):
        if dio.word(0x19a2e8 + i * 4) != value:
            raise ValueError('Siri action converter mismatch')
    if (dio.word(0x167c60) != 0xe3a02ffd or  # mov r2,#1012
            dio.arm_bl_target(0x167c40) != 0x155750 or
            plt_import(dio, 0x112d28) != 'AirPlayReceiverSessionRequestSiriAction'):
        raise ValueError('Siri implementation/request type mismatch')
    airplay = SavedELF(root / 'local_logs/p5092-analysis/firmware/libairplay.so',
                       '01c116b1674215daa0602d556a6d9b2eb48c2113ca294ea1f5d58787e3f656f2')
    if DynamicELF(airplay).symbol('AirPlayReceiverSessionRequestSiriAction')['value'] != 0x28974:
        raise ValueError('Siri entry mismatch')
    base = (0x28990 + airplay.word(0x28a4c) + airplay.word(0x28a58)) & 0xffffffff
    for offset, expected in {0x188: 'type', 0x340: 'requestSiri',
                              0x354: 'siriAction', 0x2e4: 'params'}.items():
        if airplay.string(base + offset + 8) != expected:
            raise ValueError('Siri dictionary constant mismatch')
    if airplay.arm_bl_target(0x28a34) != 0x18880:
        raise ValueError('Siri SendCommand mismatch')


def verify_night_text_input(root):
    """Pin Java/COMM/adapter/AirPlay namespaces and execute two stock ARM slices.

    Selected instructions run with synthetic objects only. No native firmware,
    real COMM broker, phone or head unit is started.
    """
    from unicorn import Uc, UC_ARCH_ARM, UC_MODE_ARM
    from unicorn.arm_const import (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2,
                                  UC_ARM_REG_R3, UC_ARM_REG_R5, UC_ARM_REG_R6,
                                  UC_ARM_REG_R7, UC_ARM_REG_R10)
    java = {
        'org/dsi/ifc/carplay/DSICarplay.class':
            '51f27d3c716793d02331a6d5d4b90cc367f1f686036624d3f0ceaaf2e7337377',
        'de/esolutions/fw/comm/dsi/carplay/impl/DSICarplayProxy.class':
            '41c7cf17e764eeccbff2914d7f0362d8549597b72a2e9e015a1d6c7541fac5bf',
        'de/audi/app/terminalmode/dsi/carplay/CarplayDSILifecycleController$DSICarplayListenerImpl$2.class':
            'f62997a1b06e54f7e1165b13d6b1eaf82260e23bc26c94c8b2c2c4005ba7cf3d',
    }
    # Hashes pin the actual classes inspected with javap, including constant
    # values, request signatures and the HMI state==ACTIVE Boolean conversion.
    with zipfile.ZipFile(root / 'local_logs/p5092-analysis/P5092-lsd.jar') as jar:
        for name, digest in java.items():
            if hashlib.sha256(jar.read(name)).hexdigest() != digest:
                raise ValueError('Inspected night/text Java class changed: ' + name)
    dio = SavedELF(root / 'local_logs/p5092-analysis/firmware/dio_manager',
                   'a75b00633afd15ca55ceacbcc4ecc105c1c3f46bd2f54db07c81cec1f8160b1d')
    airplay = SavedELF(root / 'local_logs/p5092-analysis/firmware/libairplay.so',
                       '01c116b1674215daa0602d556a6d9b2eb48c2113ca294ea1f5d58787e3f656f2')
    factory = SavedELF(root / 'local_logs/p5092-comm-libraries.hg55x9j0/files/'
                       'lib/factories/libdsicarplayproxy.so',
                       '768ccaa173916a9bcf07ad75ee5ad6bf433ae2bafec906f81474fbcf5761e509')
    verify_startup(dio, factory)
    if (factory.word(0x861c) != 0xe5dd140f or
            dio.arm_bl_target(0x167cf0) != 0x155838 or
            dio.arm_bl_target(0x155888) != 0x112548 or
            plt_import(dio, 0x112548) != 'AirPlayReceiverSessionSetNightMode' or
            dio.word(0x167d10) != 0xe30023f3):  # request type 1011
        raise ValueError('Night-mode native argument/call/request type mismatch')
    dynamic = DynamicELF(airplay)
    if dynamic.symbol('AirPlayReceiverSessionSetNightMode')['value'] != 0x28768:
        raise ValueError('Night-mode AirPlay entry mismatch')
    got = (0x2878c + airplay.word(0x2886c)) & 0xffffffff
    pool = (got + airplay.word(0x28878)) & 0xffffffff
    for offset, expected in {0x188: 'type', 0x2f4: 'setNightMode',
                              0x30c: 'nightMode', 0x2e4: 'params'}.items():
        if airplay.string(pool + offset + 8) != expected:
            raise ValueError('Night-mode dictionary constant mismatch')
    for literal, name in ((0x2887c, 'kCFLBooleanFalse'), (0x28880, 'kCFLBooleanTrue')):
        slot = (got + airplay.word(literal)) & 0xffffffff
        if dynamic.symbols[dynamic.relocations[slot][1]]['name'] != name:
            raise ValueError('Night-mode Boolean constant mismatch')
    if airplay.arm_bl_target(0x28840) != 0x18880:
        raise ValueError('Night-mode SendCommand mismatch')
    got = (0x162f78 + dio.word(0x16324c)) & 0xffffffff
    pool = (got + dio.word(0x15ae70)) & 0xffffffff
    for offset, expected in ((0x208, 'hidSetInputMode'), (0x220, 'hidInputMode')):
        if dio.string(pool + offset + 8) != expected:
            raise ValueError('Text-input command constant mismatch')
    for address, word in {
            0x15ae04: 0xe2561000, 0x15ae08: 0x13a01001,
            0x15ae0c: 0xe59501e0, 0x15ae10: 0xe3a02001,
            0x168c38: 0xe35a0000, 0x168c3c: 0x13a02001, 0x168c40: 0x03a02002,
            0x181a8c: 0xe3a0100a, 0x181af8: 0xe5933028,
            }.items():
        if dio.word(address) != word:
            raise ValueError('Text-input ARM boundary mismatch at %#x' % address)
    if (dio.arm_bl_target(0x15addc) != 0x112764 or
            plt_import(dio, 0x112764) != 'CFDictionaryGetInt64' or
            dio.arm_bl_target(0x15ae14) != 0x168c04):
        raise ValueError('Text-input numeric decoder / listener mismatch')
    owner = DynamicELF(dio)
    vtable = owner.symbol('_ZTVN3dio15CDSICarplayImplE')['value'] + 8
    if owner.relocated_word(vtable + 0x64) != 0x181a28:
        raise ValueError('Text-input cached setter mismatch')
    got = (0x181a70 + dio.word(0x181b74)) & 0xffffffff
    if not dio.string((got + dio.word(0x181b78)) & 0xffffffff).startswith('listener_updateTextInputState:'):
        raise ValueError('Text-input reply listener label mismatch')
    replies = DynamicELF(factory)
    if (replies.relocated_word(0x12488 + 40) != 0xf398 or
            factory.word(0xf410) != 0xe3a0201d):  # reply slot 10, COMM method 29
        raise ValueError('Text-input reply slot/method mismatch')
    def machine(start, end):
        m = Uc(UC_ARCH_ARM, UC_MODE_ARM)
        page = start & ~0xfff
        m.mem_map(page, 0x1000)
        m.mem_write(start, dio.read(start, end - start))
        m.mem_map(0x5000000, 0x3000)
        return m
    modes = []
    for value, expected in ((0, 0), (1, 1), (2, 1), (0xffffffff, 1)):
        m = machine(0x15ae04, 0x15ae14)
        m.mem_write(0x50001e0, struct.pack('<I', 0x5001000))
        m.reg_write(UC_ARM_REG_R5, 0x5000000)
        m.reg_write(UC_ARM_REG_R6, value)
        m.emu_start(0x15ae04, 0x15ae14, count=4)
        if (m.reg_read(UC_ARM_REG_R0), m.reg_read(UC_ARM_REG_R1), m.reg_read(UC_ARM_REG_R2)) != (0x5001000, expected, 1):
            raise ValueError('Text-input numeric normalization oracle failed')
        modes.append({'hidInputMode': value, 'dsi_state': expected, 'valid': True})
    for state in (0, 1):
        for valid, expected in ((0, 2), (1, 1)):
            m = machine(0x168c34, 0x168c50)
            m.mem_write(0x5000000, struct.pack('<I', 0x5001000))
            m.mem_write(0x5001064, struct.pack('<I', 0x5002000))
            m.reg_write(UC_ARM_REG_R5, 0x5000000)
            m.reg_write(UC_ARM_REG_R7, state)
            m.reg_write(UC_ARM_REG_R10, valid)
            m.emu_start(0x168c34, 0x168c50, count=7)
            if (m.reg_read(UC_ARM_REG_R0), m.reg_read(UC_ARM_REG_R1),
                    m.reg_read(UC_ARM_REG_R2), m.reg_read(UC_ARM_REG_R3)) != (0x5000000, state, expected, 0x5002000):
                raise ValueError('Text-input validity / setter ABI oracle failed')
    return {'slot9': {'rpc': 'requestNightMode(bool)', 'comm_method': 10, 'request_type': 1011,
                       'airplay': {'type': 'setNightMode', 'params': {'nightMode': 'Boolean'}}},
            'attribute10': {'name': 'TEXTINPUTSTATE', 'inactive': 0, 'active': 1,
                            'command': 'hidSetInputMode', 'field': 'hidInputMode',
                            'reply_slot': 10, 'reply_comm_method': 29, 'vectors': modes},
            'scope': 'Pinned Java and native artifacts; selected ARM instructions with synthetic objects; no HU'}


def verify_request_ui(root):
    airplay = SavedELF(root / 'local_logs/p5092-analysis/firmware/libairplay.so',
                       '01c116b1674215daa0602d556a6d9b2eb48c2113ca294ea1f5d58787e3f656f2')
    dynamic = DynamicELF(airplay)
    if dynamic.symbol('AirPlayReceiverSessionRequestUI')['value'] != 0x28884:
        raise ValueError('RequestUI entry mismatch')
    # Inline CFString constants have an eight-byte prefix in this firmware.
    base = (0x288a0 + airplay.word(0x28964) + airplay.word(0x28970)) & 0xffffffff
    for offset, expected in {0x188: 'type', 0x320: 'requestUI',
                              0x334: 'url', 0x2e4: 'params'}.items():
        if airplay.string(base + offset + 8) != expected:
            raise ValueError('RequestUI dictionary constant mismatch')
    if (plt_import(airplay, 0x19f54) != 'CFDictionarySetValue' or
            plt_import(airplay, 0x18880) != 'AirPlayReceiverSessionSendCommand' or
            airplay.arm_bl_target(0x28900) != 0x18880 or
            airplay.word(0x288e8) != 0xe3580000 or
            airplay.word(0x288ec) != 0x1a000009):
        raise ValueError('RequestUI optional URL / SendCommand path mismatch')


def verify_reverse_lookup(root, comm):
    """Execute the stock lookup, independently of the provider implementation."""
    from unicorn import Uc, UC_ARCH_ARM, UC_MODE_ARM
    from unicorn.arm_const import UC_ARM_REG_R0

    dio = SavedELF(root / 'local_logs/p5092-analysis/firmware/dio_manager',
                   'a75b00633afd15ca55ceacbcc4ecc105c1c3f46bd2f54db07c81cec1f8160b1d')
    for address, word in {0x1817bc: 0xe5900004, 0x1817c0: 0xe590c004,
                          0x1817c4: 0xe28cc012, 0x1817c8: 0xe790c10c,
                          0x1817cc: 0xe1a0000c}.items():
        if dio.word(address) != word:
            raise ValueError('Stock reverse interface lookup mismatch')
    header = (root / 'src/carplay_manager/dsicarplay/dsicarplay_internal.h').read_text()
    for name, expected in {'WD_PROXY_STYLE_OFFSET': 4,
                           'WD_PROXY_IMPLEMENTATIONS_OFFSET': 72,
                           'WD_PROXY_IMPLEMENTATION_COUNT': 2}.items():
        match = re.search(r'#define\s+' + name + r'\s+(0x[0-9a-f]+|\d+)u', header)
        if not match or int(match[1], 0) != expected:
            raise ValueError('Provider reverse lookup layout mismatch: ' + name)
    machine = Uc(UC_ARCH_ARM, UC_MODE_ARM)
    machine.mem_map(0x181000, 0x1000)
    machine.mem_write(0x1817bc, dio.read(0x1817bc, 20))
    machine.mem_map(0x5000000, 0x1000)
    proxy, tracked = 0x5000000, 0x5000100
    machine.mem_write(proxy + 4, struct.pack('<I', tracked))
    machine.mem_write(tracked + 72, struct.pack('<II', 0x5000200, 0x5000300))
    for style, expected in [(0, 0x5000200), (1, 0x5000300)]:
        machine.mem_write(tracked + 4, struct.pack('<I', style))
        machine.reg_write(UC_ARM_REG_R0, proxy)
        machine.emu_start(0x1817bc, 0x1817d0, count=5)
        if machine.reg_read(UC_ARM_REG_R0) != expected:
            raise ValueError('Stock reverse interface oracle failed')
    # The fifth virtual slot actually resolves to waitUntilAlive. Never treat
    # its void return register as a pointer (the first live probe exposed this).
    dynamic = DynamicELF(comm)
    vtable = dynamic.symbol('_ZTVN4comm12ProxyTrackedE')['value']
    wait = dynamic.symbol('_ZN4comm13LifecycleImpl14waitUntilAliveEv')['value']
    if dynamic.relocated_word(vtable + 8 + 20) != wait:
        raise ValueError('ProxyTracked lifecycle vtable mismatch')
    for address, word in {0x4ea94: 0xe593300c, 0x4ea98: 0xe12fff33,
                          0x4ea9c: 0xe3500000, 0x4eaa0: 0x0a00009f}.items():
        if comm.word(address) != word:
            raise ValueError('Event isA dispatch ABI mismatch')
    factory = SavedELF(root / 'local_logs/p5092-comm-libraries.hg55x9j0/files/'
                       'lib/factories/libdsicarplayproxy.so',
                       '768ccaa173916a9bcf07ad75ee5ad6bf433ae2bafec906f81474fbcf5761e509')
    verify_startup(dio, factory)


def inspect(root, libraries):
    source = (root / 'src/carplay_manager/dsicarplay/dsicarplay_native.c').read_text()
    exported = set()
    for path, size, crc in re.findall(r'\{"(/eso/[^" ]+)",\s*(\d+),\s*0x([0-9a-f]+)u', source):
        file = libraries / path.removeprefix('/eso/')
        data = file.read_bytes()
        if len(data) != int(size) or zlib.crc32(data) != int(crc, 16):
            raise ValueError('Pinned library mismatch: ' + str(file))
        elf = SavedELF(file, hashlib.sha256(data).hexdigest())
        dynamic = DynamicELF(elf)
        exported.update(s['name'] for s in dynamic.symbols if s['section'])
    source = re.sub(r'"\s*"', '', source)
    required = set(re.findall(r'"(_Z[^" ]+)"', source))
    # operator new is supplied by the firmware C++ dependency, as in the
    # existing handoff helper; the captured six-library set does not define it.
    missing = required - exported - {'_Znwj'}
    if missing:
        raise ValueError('Missing exported ABI: ' + ', '.join(sorted(missing)))
    file = libraries / 'lib/factories/libdsicarplayproxy.so'
    elf = SavedELF(file, '768ccaa173916a9bcf07ad75ee5ad6bf433ae2bafec906f81474fbcf5761e509')
    dynamic = DynamicELF(elf)
    for offset, expected in {0: 0xe9a8, 4: 0xe670, 16: 0xc824, 20: 0xcae0, 24: 0xcda8, 28: 0xd064, 32: 0xfe20, 56: 0xfae8, 60: 0xf6d0}.items():
        if dynamic.relocated_word(0x12488 + offset) != expected:
            raise ValueError('Typed reply slot mismatch')
    comm = SavedELF(libraries / 'lib/libcomm.so',
                    '2192171fc6e13de701d07fae62369363a91d4763617f05f13a48532a05d0e42d')
    for address, word in {0x4d828: 0xe5913004, 0x4d834: 0xe5933000,
                          0x4d838: 0xe5933008, 0x4d83c: 0xe12fff33}.items():
        if comm.word(address) != word:
            raise ValueError('Active-object event ABI mismatch')
    verify_reverse_lookup(root, comm)
    verify_request_ui(root)
    verify_request_siri(root)
    verify_night_text_input(root)
    print(f'P5092 DSICarplay: {len(required - {"_Znwj"})} pinned exports, '
          'six library fingerprints, typed reply slots, stock ARM reverse lookup '
          'and event isA/startup/configuration ABI, RequestUI/Siri/Night envelopes and TextInput ARM vectors PASS')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--libraries', type=Path,
                        default=Path('local_logs/p5092-comm-libraries.hg55x9j0/files'))
    args = parser.parse_args()
    inspect(Path(__file__).resolve().parents[2], args.libraries)
