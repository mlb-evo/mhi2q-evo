"""Pinned, offline P5092 vehicle source ABI entry points.

Executes only generated library static initialization and getProxyStubFactory
in local Unicorn. Every external call is intercepted; no native firmware library,
COMM agent, socket, head unit, or real measurement is used. UUID constructor
arguments are recorded, NOT their opaque native representation. This does not
establish callback argument layouts, provider lifetime, or runtime readiness.
"""
import json
from pathlib import Path
import struct
import zipfile
import hashlib

from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.inspect_p5092_comm_runtime import DynamicELF

ROOT = Path(__file__).resolve().parents[2]
LIBRARIES = ROOT / 'local_logs/p5092-comm-libraries.hg55x9j0/files/lib/factories'
UUID_CONSTRUCTOR = '_ZN3ipl4UUIDC1Ejjjthhhhhh'
MOCKED_IMPORTS = frozenset((UUID_CONSTRUCTOR, '_ZN4osal8MutexOps4initEP5_syncbbb',
                          '__aeabi_atexit', '__register_frame_info', 'memset'))
SPECS = {
    'libasimmxesoposproviderfullproxy.so': {
        'sha256': '052df6542b78e8f479776234cec43dfa0a8dd09ef231349fcda20cbe096174b8',
        'table': 0xf580,
        'uuids': (
            (0x3a8ac390, 0x4251, 0x11e3, 0x9434, 0, 0x0c, 0x29, 0xe6, 0x8a, 0x4a),
            (0x2c5da29e, 0x82ab, 0x5b99, 0x8f06, 0x68, 0xcf, 0xdd, 0x97, 0xc8, 0x47),
            (0x4325a74a, 0x4251, 0x11e3, 0x9bb9, 0, 0x0c, 0x29, 0xe6, 0x8a, 0x4a),
            (0x995a4140, 0xc7f3, 0x5205, 0x8335, 0xd1, 0x30, 0x59, 0x86, 0x7b, 8)),
        'reply_vtable': 0xf278,
        'callbacks': {'nmea_vector': (1, 0xaed4, 25)},
    },
    'libdsicarkombiproxy.so': {
        'sha256': '4e86019534613fe699857c9bae9768005990bc5a5b3adefab7e0bbe4c7765987',
        'table': 0x65e18,
        'uuids': (
            (0x2134aec9, 0xb386, 0x5e87, 0xba1a, 0x0c, 0x71, 0xe4, 0x6a, 0x44, 0xb4),
            (0x055e4089, 0x6e85, 0x5d64, 0x8e84, 0xa3, 0x1f, 0xb5, 0x0a, 0x25, 1),
            (0x410c0a95, 0xec80, 0x5576, 0xa934, 0x6b, 0xb9, 0xb4, 0xf8, 0xe0, 0x57),
            (0x0b6e44e5, 0x5925, 0x5a98, 0x9005, 0x9b, 0xb4, 0x59, 0x1a, 0x4b, 0x48)),
        'reply_vtable': 0x658d0,
        'callbacks': {'updateBCViewOptions': (12, 0x48ad0, 207),
                      'updateBCCurrentRange1': (16, 0x484bc, 39),
                      'updateBCOutsideTemperature': (45, 0x3d1ec, 55),
                      'updateBCTotalCurrentRange': (80, 0x3c3b0, 124)},
    },
    'libdsigeneralvehiclestatesproxy.so': {
        'sha256': '0903ed61faad145c5af3c7d336f9ff2f5e33e5f82b7d83dd096b93bb31edda26',
        'table': 0x187a4,
        'uuids': (
            (0xb42dbadf, 0xa9fa, 0x5690, 0xa989, 0xec, 0xb9, 9, 0xb1, 0x85, 0x55),
            (0x9f1abdbc, 0xe5ef, 0x576b, 0x8e65, 0xc0, 0xaa, 0xee, 0x0e, 0x24, 0x84),
            (0xbe2f0709, 0x0d19, 0x5602, 0x8c96, 0x36, 0x66, 0x4d, 0xb9, 0xba, 0xa5),
            (0x1478b2dc, 0xc598, 0x51ec, 0x96fc, 5, 0xc4, 0x41, 0x9e, 0xeb, 0xa2)),
        'reply_vtable': 0x18450,
        'callbacks': {'updateTankInfo': (1, 0xdb7c, 28),
                      'updateReverseGear': (4, 0x1208c, 31),
                      'updateVehicleStandstill': (5, 0x12bac, 32)},
    },
    'libdsicarvehiclestatesproxy.so': {
        'sha256': '5c1a5dc7fcd53d54c3fb1b8d8bd801e5c87b53240e0a3d2c1b9f2e81fa67b694',
        'table': 0x18cf8,
        'uuids': (
            (0x529dbcfc, 0x8a30, 0x59cd, 0x9267, 0x87, 0xca, 0x78, 0x82, 0x87, 0x18),
            (0x0d2c16a0, 0xaed7, 0x5c28, 0x9333, 0xeb, 0xa1, 0x91, 0x3d, 9, 0xab),
            (0x01233b5d, 0x75cd, 0x5163, 0x928f, 0xf1, 0x0a, 0x23, 0xcc, 0xd2, 0xe7),
            (0x49b8560c, 0x29e3, 0x50ed, 0xb6e3, 0x35, 0x66, 0x7b, 0x14, 0xad, 0x8f)),
        'reply_vtable': 0x189a8,
        'callbacks': {'updateDynamicVehicleInfoHighFrequent': (10, 0xf0c4, 53),
                      'updateDynamicVehicleInfoMidFrequent': (11, 0xf38c, 51)},
    },
}
JAVA_HASHES = {
    'org/dsi/ifc/carkombi/DSICarKombi.class':
        '10a31bfec76a6bb84b93216da8923644a0d45ea967804d7ef83599eef875e9da',
    'de/esolutions/fw/comm/dsi/carkombi/impl/DSICarKombiReplyService.class':
        '272257e21c4c592b2a708498a8524e47a029eeb928a6c689545fa0820d364e54',
    'de/esolutions/fw/comm/dsi/generalvehiclestates/impl/DSIGeneralVehicleStatesReplyService.class':
        '2c13a9e66baf485aa1f044659526d31a6e2860bf2776a49ee86bfd83e9ea317b',
    'de/esolutions/fw/comm/dsi/carvehiclestates/impl/DSICarVehicleStatesReplyService.class':
        'f77f623f1fc2bd8dd8a767700807a820cf22c3a9cf453440fc81860dc741fa51',
    'org/dsi/ifc/carvehiclestates/DSICarVehicleStates.class':
        '124fb6e113e895cf59ff1f3b11fa0e12586147609e7743cb6fcd9b5d83027e20',
}
LAYOUT_WORDS = {
    # Independent saved ARM serializer reads, not compiled adapter offsets.
    'libdsicarkombiproxy.so': {
        0x5650: 0xe1c520d8,  # CarBCDistance double +8
        0x5674: 0xe5951010,  # CarBCDistance unit +16
        0x6464: 0xe5951004,  # CarBCCurrentRange integer +4
        0x6484: 0xe5951008,  # CarBCCurrentRange unit +8
        0x90b0: 0xe5951004,  # CarBCTemperature float +4
        0x90d0: 0xe5951008,  # CarBCTemperature unit +8
        0x11b08: 0xe595239c,  # BCViewOptions.configuration SharedPtr control
        0x11b1c: 0xe59523a0,  # BCViewOptions.configuration pointer
        0x9160: 0xe5911000,  # BCConfiguration.primaryEngineType
        0x918c: 0xe5961004,  # BCConfiguration.secondaryEngineType
    },
    'libdsicarvehiclestatesproxy.so': {
        0x3d3c: 0xe285102c,  # HighFrequent displayed-speed SharedPtr +44
        0x3e10: 0xe2851050,  # HighFrequent real-speed SharedPtr +80
        0x2d70: 0xe5951004,  # CarBCSpeed float +4
        0x2d90: 0xe5951008,  # CarBCSpeed unit +8
        0x3420: 0xe285101c,  # MidFrequent automaticGearShiftTransMode +28
        0x15200: 0xe593302c,  # Dispatch to reply slot 11
    },
}


def check_method(elf, entry, expected):
    from capstone import Cs, CS_ARCH_ARM, CS_MODE_ARM
    from capstone.arm import ARM_OP_IMM, ARM_REG_R2
    md = Cs(CS_ARCH_ARM, CS_MODE_ARM)
    md.detail = True
    immediate = None
    for insn in md.disasm(elf.read(entry, 256), entry):
        op = insn.operands
        if insn.mnemonic == 'mov' and op[0].reg == ARM_REG_R2 and op[1].type == ARM_OP_IMM:
            immediate = op[1].imm
        if insn.mnemonic == 'strh' and op[0].reg == ARM_REG_R2 and immediate is not None:
            if immediate != expected:
                raise ValueError('COMM method mismatch at %#x' % entry)
            return
    raise ValueError('COMM method store not found at %#x' % entry)


def factory_uuid_arguments(elf, dynamic, spec):
    from unicorn import Uc, UC_ARCH_ARM, UC_MODE_ARM, UC_HOOK_CODE
    from unicorn.arm_const import (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2,
                                   UC_ARM_REG_R3, UC_ARM_REG_SP, UC_ARM_REG_LR, UC_ARM_REG_PC)
    base, stack, stop, imports = 0x100000, 0xc00000, 0xa00000, 0xb00000
    machine = Uc(UC_ARCH_ARM, UC_MODE_ARM)
    machine.mem_map(base, 0x200000)
    machine.mem_map(stack - 0x10000, 0x20000)
    machine.mem_map(stop, 0x1000)
    machine.mem_map(imports, 0x10000)
    for address, offset, size in elf.segments:
        machine.mem_write(base + address, elf.raw[offset:offset + size])

    def put(address, value):
        machine.mem_write(address, struct.pack('<I', value))

    def word(address):
        return struct.unpack('<I', machine.mem_read(address, 4))[0]

    external, addresses = {}, {}
    for symbol in dynamic.symbols:
        if not symbol['section'] and symbol['name']:
            address = imports + len(external) * 4
            external[address] = symbol['name']
            addresses[symbol['name']] = address
    for address, (kind, index) in dynamic.relocations.items():
        value = elf.word(address)
        if kind == 23:  # R_ARM_RELATIVE
            value += base
        elif kind in (2, 21):  # R_ARM_ABS32, R_ARM_GLOB_DAT
            symbol = dynamic.symbols[index]
            target = base + symbol['value'] if symbol['section'] else addresses[symbol['name']]
            value = target + (value if kind == 2 else 0)
        else:
            raise ValueError('Unexpected relocation type')
        put(base + address, value)
    for offset in range(0, dynamic.tags[2], 8):
        slot, info = struct.unpack('<II', elf.read(dynamic.tags[23] + offset, 8))
        if info & 255 != 22:  # R_ARM_JUMP_SLOT
            raise ValueError('Unexpected PLT relocation')
        symbol = dynamic.symbols[info >> 8]
        put(base + slot, base + symbol['value'] if symbol['section'] else addresses[symbol['name']])
    records, called = [], set()
    registers = (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3)

    def intercept(unused, pc, size, context):
        if pc not in external:
            return
        name = external[pc]
        if name not in MOCKED_IMPORTS:
            raise ValueError('Unreviewed constructor import: ' + name)
        called.add(name)
        args = [machine.reg_read(register) for register in registers]
        if name == UUID_CONSTRUCTOR:
            sp = machine.reg_read(UC_ARM_REG_SP)
            records.append(tuple(args[1:] + [word(sp + i * 4) for i in range(7)]))
            # Marker only: the native opaque UUID layout is not emulated.
            put(args[0], len(records))
        elif name == 'memset':
            machine.mem_write(args[0], bytes([args[1] & 255]) * args[2])
        machine.reg_write(UC_ARM_REG_R0, args[0] if name == 'memset' else 0)
        machine.reg_write(UC_ARM_REG_PC, machine.reg_read(UC_ARM_REG_LR))

    machine.hook_add(UC_HOOK_CODE, intercept)

    def run(entry):
        machine.reg_write(UC_ARM_REG_SP, stack - 0x100)
        machine.reg_write(UC_ARM_REG_LR, stop)
        machine.emu_start(entry, stop, count=1000000)
        if machine.reg_read(UC_ARM_REG_PC) != stop:
            raise ValueError('Constructor instruction budget exhausted')

    for offset in range(0, dynamic.tags[27], 4):
        run(word(base + dynamic.tags[25] + offset))
    if tuple(records) != spec['uuids'] or called != MOCKED_IMPORTS:
        raise ValueError('Factory constructor UUID/import mismatch')
    machine.reg_write(UC_ARM_REG_R0, stack)
    run(base + dynamic.symbol('getProxyStubFactory')['value'])
    if machine.reg_read(UC_ARM_REG_R0) != base + spec['table'] or word(stack) != 2:
        raise ValueError('Factory table/count mismatch')
    return records


def inspect():
    with zipfile.ZipFile(ROOT / 'local_logs/p5092-analysis/P5092-lsd.jar') as jar:
        for name, digest in JAVA_HASHES.items():
            if hashlib.sha256(jar.read(name)).hexdigest() != digest:
                raise ValueError('Reviewed Java class mismatch: ' + name)
    report = {}
    for name, spec in SPECS.items():
        elf = SavedELF(LIBRARIES / name, spec['sha256'])
        dynamic = DynamicELF(elf)
        for address, expected in LAYOUT_WORDS.get(name, {}).items():
            if elf.word(address) != expected:
                raise ValueError('Native measurement layout mismatch at %#x' % address)
        for callback, (slot, entry, method) in spec['callbacks'].items():
            if dynamic.relocated_word(spec['reply_vtable'] + slot * 4) != entry:
                raise ValueError('Reply slot mismatch: ' + callback)
            check_method(elf, entry, method)
        report[name] = {'sha256': elf.sha256, 'uuid_constructor_arguments':
                        factory_uuid_arguments(elf, dynamic, spec),
                        'reply_vtable': spec['reply_vtable'], 'callbacks': spec['callbacks']}
    return {'scope': 'Offline entry points only; no callback layout/lifetime or runtime proof',
            'libraries': report, 'reviewed_java_class_hashes': JAVA_HASHES}


if __name__ == '__main__':
    print(json.dumps(inspect(), indent=2))
