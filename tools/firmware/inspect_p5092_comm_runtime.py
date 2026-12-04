#!/usr/bin/env python3
"""Inspect stripped, saved P5092 COMM ELF via dynamic tables; no HU access."""
import argparse
import json
from pathlib import Path
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.inspect_p5092_wireless_integration import expect_words
from tools.firmware.inspect_p5092_loader import plt_import

COMM_HASH = '2192171fc6e13de701d07fae62369363a91d4763617f05f13a48532a05d0e42d'
IPL_HASH = 'e88599cf4524569b32b6f8e6b36493c86a677de3474390ad43d2e5d957dd277e'
DT_NULL, DT_HASH, DT_STRTAB, DT_SYMTAB = 0, 4, 5, 6
DT_SYMENT, DT_REL, DT_RELSZ, DT_RELENT = 11, 17, 18, 19
PT_DYNAMIC = 2
R_ARM_ABS32, R_ARM_GLOB_DAT, R_ARM_RELATIVE = 2, 21, 23


class DynamicELF:
    """File-backed ELF32 dynamic symbols/REL entries, including stripped files."""
    def __init__(self, elf):
        self.elf = elf
        raw = elf.raw
        offset = struct.unpack_from('<I', raw, 28)[0]
        size, count = struct.unpack_from('<HH', raw, 42)
        self.tags = {}
        for i in range(count):
            kind, start, _, _, length, _, _, _ = struct.unpack_from(
                '<8I', raw, offset + i * size)
            if kind != PT_DYNAMIC:
                continue
            for at in range(start, start + length, 8):
                tag, value = struct.unpack_from('<II', raw, at)
                if tag == DT_NULL:
                    break
                self.tags[tag] = value
        rel_size = self.tags.get(DT_RELSZ, 0)
        if (self.tags.get(DT_SYMENT) != 16 or
                self.tags.get(DT_RELENT, 8) != 8 or rel_size % 8 or
                (rel_size and (DT_REL not in self.tags or DT_RELENT not in self.tags))):
            raise ValueError('Unsupported ELF32 dynamic entry sizes')
        self.symbols = []
        for i in range(elf.word(self.tags[DT_HASH] + 4)):
            name, value, length, info, other, section = struct.unpack(
                '<IIIBBH', elf.read(self.tags[DT_SYMTAB] + i * 16, 16))
            self.symbols.append({'name': elf.string(self.tags[DT_STRTAB] + name),
                                 'value': value, 'size': length, 'section': section})
        self.relocations = {}
        for offset in range(0, rel_size, 8):
            address, info = struct.unpack('<II', elf.read(self.tags[DT_REL] + offset, 8))
            if address in self.relocations:
                raise ValueError('Duplicate dynamic relocation')
            self.relocations[address] = (info & 255, info >> 8)

    def symbol(self, name):
        found = [s for s in self.symbols if s['name'] == name and s['section']]
        if len(found) != 1:
            raise ValueError('Expected one defined symbol: ' + name)
        return found[0]

    def relocated_word(self, address):
        """Resolve at base zero; never substitute addresses from another ELF."""
        value = self.elf.word(address)
        if address not in self.relocations:
            return value
        kind, index = self.relocations[address]
        if kind == R_ARM_RELATIVE:
            return value
        symbol = self.symbols[index]
        if not symbol['section']:
            raise ValueError('External relocation: ' + symbol['name'])
        if kind == R_ARM_GLOB_DAT:
            return symbol['value']
        if kind == R_ARM_ABS32:
            return (symbol['value'] + value) & 0xffffffff
        raise ValueError('Unsupported ARM relocation: %d' % kind)


def inspect_initialization(comm, ipl):
    """Pin diagnostic reads/callbacks to captured ARM code, not host mocks."""
    dynamic = DynamicELF(comm)
    receiver = dynamic.symbol('_ZTVN4comm25AgentStarterEventReceiverE')['value']
    if receiver != 0xc67a0:
        raise ValueError('Unexpected starter receiver vtable')
    if (dynamic.relocated_word(receiver + 8) != 0x679b4 or
            dynamic.relocated_word(receiver + 12) != 0x67b50):
        raise ValueError('Unexpected starter receiver destructor slots')
    # Third slot is pure virtual; the adapter must implement receive there.
    try:
        dynamic.relocated_word(receiver + 16)
    except ValueError as error:
        if '__cxa_pure_virtual' not in str(error):
            raise
    else:
        raise ValueError('Expected pure virtual receive')
    expect_words(comm, {
        0x5fed4: 0xe5d03110,  # transport config byte read
        0x600cc: 0xe5c40110,  # transport init result stored
        0x60080: 0xe5c40111,  # setupTransport result stored
        0x5ffec: 0x15d44112,  # final start latch read
        0x521cc: 0xe3a03fa1,  # broker ID offset = 0x284
        0x521d4: 0xe19030f3,  # signed halfword broker ID read
        0x5cc74: 0x05c432c0,  # configured id zero -> dynamic flag
        0x68080: 0xe5973000,  # event is one int
        0x680fc: 0xe3a02002,  # failed state after event 1
        0x68108: 0xe5853018,  # Detail is one int
        0x600a8: 0xe5933008,  # receive slot at vtable+8
    })
    expect_words(ipl, {
        0x3c76c: 0xe2866e12,  # each ErrorObject = 0x120
        0x3c774: 0xe3560c09,  # eight objects = 0x900
        0x3c78c: 0xe585b90c,  # action at storage+0x90c
        0x3c798: 0xe5859914,  # context at +0x914, allocation needs 0x918
        0x3bc7c: 0xe5900004,  # ErrorObject::id
        0x3bc84: 0xe5900010,  # ErrorObject::reason
        0x3c1c4: 0x15930008,  # ErrorStorage::file: file pointer, not numeric line
        0x3cb84: 0xe594c00c,  # native dump source line
        0x3cb5c: 0xe594e114,  # native dump process/thread scalar
        0x3cb90: 0xe594411c,  # next chain pointer
        0x3c570: 0xe12fff3c,  # action callback dispatch
    })
    return {'error_storage_bytes': 0x918, 'error_chain_limit': 8,
            'error_file_offset': 8, 'error_line_offset': 12,
            'receiver_receive_slot': 8, 'event_bytes': 4, 'detail_bytes': 4,
            'events': {'started': 0, 'failed': 1},
            'detail_meanings': 'raw; not assigned',
            'agent_offsets': {'id': 0x10, 'transport_config': 0x110,
                              'transport_setup': 0x111, 'start_latch': 0x112,
                              'dynamic_id': 0x2c0, 'broker_id': 0x284}}


def native_error_metadata(ipl):
    """Execute saved file accessor and dump line read with captured line 210.

    ErrorStorage::file() reads ErrorObject+8. The native dump reads +12 as
    the numeric source line; +0x114/+0x118 are process/thread scalars.
    No diagnostic adapter constants or host C mock determine these reads.
    """
    from unicorn import Uc, UC_ARCH_ARM, UC_MODE_ARM
    from unicorn.arm_const import UC_ARM_REG_R0, UC_ARM_REG_R4, UC_ARM_REG_R12
    machine = Uc(UC_ARCH_ARM, UC_MODE_ARM)
    machine.mem_map(0, 0x50000)
    for address, offset, size in ipl.segments:
        machine.mem_write(address, ipl.raw[offset:offset + size])
    machine.mem_map(0x5000000, 0x10000)
    tls, error, filename = 0x5000000, 0x5001000, 0x5002000
    machine.mem_write(tls, struct.pack('<I', error))
    machine.mem_write(error + 8, struct.pack('<I', filename))
    machine.mem_write(error + 12, struct.pack('<I', 0xd2))
    machine.mem_write(error + 0x114, struct.pack('<II', 1234, 7))
    machine.reg_write(UC_ARM_REG_R0, tls)
    machine.emu_start(0x3c1bc, 0x3c1c8, count=3)
    actual_file = machine.reg_read(UC_ARM_REG_R0)
    machine.reg_write(UC_ARM_REG_R4, error)
    machine.emu_start(0x3cb84, 0x3cb88, count=1)
    return actual_file, machine.reg_read(UC_ARM_REG_R12)


def native_start_status(comm, event, detail):
    """Execute saved AgentStartStatus receive/isStarted; mock only OS locks."""
    from unicorn import Uc, UC_ARCH_ARM, UC_MODE_ARM, UC_HOOK_CODE
    from unicorn.arm_const import (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2,
                                   UC_ARM_REG_SP, UC_ARM_REG_LR, UC_ARM_REG_PC)
    expect_words(comm, {0x6808c: 0x05853004, 0x68104: 0xe5852004,
                        0x6848c: 0xe5955004, 0x6849c: 0xe3550001})
    machine = Uc(UC_ARCH_ARM, UC_MODE_ARM)
    machine.mem_map(0, 0xd0000)
    for address, offset, size in comm.segments:
        machine.mem_write(address, comm.raw[offset:offset + size])
    machine.mem_map(0x5000000, 0x10000)
    status, arguments, stop = 0x5000000, 0x5001000, 0x5003000
    machine.mem_write(arguments, struct.pack('<II', event, detail))
    def guard(uc, address, size, unused):
        if address in (0x14ee4, 0x1585c, 0x152c8, 0x14bfc):
            uc.reg_write(UC_ARM_REG_R0, 0)
            uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR))
        elif not (0x68050 <= address < 0x681b8 or 0x68460 <= address < 0x684f4):
            raise ValueError('Unexpected AgentStartStatus dependency at %#x' % address)
    machine.hook_add(UC_HOOK_CODE, guard)
    for entry in (0x68050, 0x68460):
        machine.reg_write(UC_ARM_REG_R0, status)
        machine.reg_write(UC_ARM_REG_R1, arguments)
        machine.reg_write(UC_ARM_REG_R2, arguments + 4)
        machine.reg_write(UC_ARM_REG_SP, 0x500f000)
        machine.reg_write(UC_ARM_REG_LR, stop)
        machine.emu_start(entry, stop, count=200)
        if machine.reg_read(UC_ARM_REG_PC) != stop:
            raise ValueError('AgentStartStatus did not return')
    return machine.reg_read(UC_ARM_REG_R0)


def native_pending_dynamic_start(comm):
    """Execute native branch/return with configured dynamic ID and zero latch.

    The enqueue body is skipped at its boundary, not reimplemented. This pins
    the choice of that body and the fact that return reads the current latch.
    """
    from unicorn import Uc, UC_ARCH_ARM, UC_MODE_ARM, UC_HOOK_CODE
    from unicorn.arm_const import (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2,
                                   UC_ARM_REG_SP, UC_ARM_REG_LR, UC_ARM_REG_PC)
    machine = Uc(UC_ARCH_ARM, UC_MODE_ARM)
    machine.mem_map(0, 0xd0000)
    for address, offset, size in comm.segments:
        machine.mem_write(address, comm.raw[offset:offset + size])
    machine.mem_map(0x5000000, 0x10000)
    agent, stop = 0x5000000, 0x5003000
    for offset in (0x110, 0x111, 0x2c0):
        machine.mem_write(agent + offset, b'\x01')
    boundaries = []
    def guard(uc, address, size, unused):
        if address == 0x5ff28:
            boundaries.append('dynamic_enqueue')
            uc.reg_write(UC_ARM_REG_PC, 0x5ffdc)
        elif address == 0x5fff0:
            uc.reg_write(UC_ARM_REG_PC, 0x5fff4)  # local SharedPtr cleanup boundary
        elif not 0x5fed4 <= address < 0x60204:
            raise ValueError('Unexpected pending-start dependency at %#x' % address)
    machine.hook_add(UC_HOOK_CODE, guard)
    machine.reg_write(UC_ARM_REG_R0, agent)
    machine.reg_write(UC_ARM_REG_R1, 0)
    machine.reg_write(UC_ARM_REG_R2, 0)
    machine.reg_write(UC_ARM_REG_SP, 0x500f000)
    machine.reg_write(UC_ARM_REG_LR, stop)
    machine.emu_start(0x5fed4, stop, count=100)
    if machine.reg_read(UC_ARM_REG_PC) != stop or boundaries != ['dynamic_enqueue']:
        raise ValueError('Dynamic pending branch did not complete')
    return machine.reg_read(UC_ARM_REG_R0)


def inspect_provider_missing_json(util):
    # Provider::init calls fileExists, then emits JSONParserError at line210
    # when neither the selected JSON path nor the fallback exists.
    expect_words(util, {0x2c110: 0xebfff7a0, 0x2c118: 0x0a00009e,
                        0x2c39c: 0xe3530000, 0x2c3a0: 0x0a000011,
                        0x2c3fc: 0xe3a020d2})
    if plt_import(util, util.arm_bl_target(0x2c110)) != '_ZN4util6config8Provider10fileExistsEPKc':
        raise ValueError('Unexpected Provider existence check')
    base = 0x2bebc + 8 + util.word(0x2c624)
    source = util.string((base + util.word(0x2c648)) & 0xffffffff)
    if not source.endswith('/util/config/Provider.cxx'):
        raise ValueError('Unexpected Provider source')
    dynamic = DynamicELF(util)
    slot = base + util.word(0x2c64c)
    symbol = dynamic.symbols[dynamic.relocations[slot][1]]['name']
    if symbol != '_ZN4util6config15JSONParserErrorE':
        raise ValueError('Unexpected missing JSON error type')
    return {'source': 'Provider.cxx', 'line': 210, 'kind': 'json_file_missing'}


def native_start_failure_event(comm):
    """Execute the saved startCommon setup-failure callback boundary."""
    from unicorn import Uc, UC_ARCH_ARM, UC_MODE_ARM, UC_HOOK_CODE
    from unicorn.arm_const import (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2,
                                   UC_ARM_REG_R4, UC_ARM_REG_R6, UC_ARM_REG_SP,
                                   UC_ARM_REG_LR, UC_ARM_REG_PC)
    machine = Uc(UC_ARCH_ARM, UC_MODE_ARM)
    machine.mem_map(0, 0xd0000)
    for address, offset, size in comm.segments:
        machine.mem_write(address, comm.raw[offset:offset + size])
    machine.mem_map(0x5000000, 0x10000)
    agent, receiver, vtable, callback = 0x5000000, 0x5001000, 0x5002000, 0x5003000
    machine.mem_write(receiver, struct.pack('<I', vtable))
    machine.mem_write(vtable + 8, struct.pack('<I', callback))
    received = []
    def guard(uc, address, size, unused):
        if address == callback:
            if uc.reg_read(UC_ARM_REG_R0) != receiver:
                raise ValueError('Wrong receiver this pointer')
            received.append(tuple(struct.unpack('<I', bytes(uc.mem_read(
                uc.reg_read(reg), 4)))[0] for reg in (UC_ARM_REG_R1, UC_ARM_REG_R2)))
            uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR))
        elif not 0x60088 <= address < 0x600b4:
            raise ValueError('Unexpected callback dependency at %#x' % address)
    machine.hook_add(UC_HOOK_CODE, guard)
    machine.reg_write(UC_ARM_REG_R4, agent)
    machine.reg_write(UC_ARM_REG_R6, receiver)
    machine.reg_write(UC_ARM_REG_SP, 0x500f000)
    machine.emu_start(0x60088, 0x600b4, count=100)
    if machine.reg_read(UC_ARM_REG_PC) != 0x600b4 or len(received) != 1:
        raise ValueError('Native callback did not complete')
    return received[0]


def inspect(folder):
    comm = SavedELF(folder / 'libcomm.so', COMM_HASH)
    ipl = SavedELF(folder / 'libiplcommon.so', IPL_HASH)
    dynamic = DynamicELF(comm)
    required = {
        '_ZN4comm5ProxyC1ERKNS_11TrackedBase12IdentityArgsERKNS_19ServiceRegistrationENS_14InterfaceStyleEPNS_17LifecycleListenerE': 0x9d9fc,
        '_ZN4comm5Proxy7connectEv': 0x9e4f4,
        '_ZN4comm5Proxy10disconnectEv': 0x9d4e8,
        '_ZN4comm19ServiceRegistration15registerServiceEv': 0xa4b1c,
        '_ZNK4comm19ServiceRegistration7isAliveEv': 0x1cba8,
        '_ZNK4comm19ServiceRegistration17unregisterServiceEv': 0xa4a68,
        '_ZN4comm7CoreApi11getInstanceEv': 0x798e8,
        '_ZN4util10serializer17DefaultSerializerlsEb': 0x3c7b4,
        '_ZN4util10serializer9serializeERNS0_17IStreamSerializerERKNS_14UnicodeString8E': 0x71388,
    }
    for name, address in required.items():
        if dynamic.symbol(name)['value'] != address:
            raise ValueError('Unexpected symbol address: ' + name)
    expect_words(comm, {
        0x9da20: 0xe3a00084,  # allocation of tracked proxy
        0x9d9d0: 0xe59cc010,  # CoreApi tracking dispatch
        0x9e56c: 0xe5936014,  # CoreApi connect dispatch
        0xa4b94: 0xe593801c,  # CoreApi service registration dispatch
        0xa4bd4: 0xe1a05000,  # preserve raw CoreApi return value in r5
        0xa4b48: 0xe1a00005,  # registerService returns that value in r0
        0x3c818: 0x13a070ff,  # true serializer byte is 0xff
        0x3c81c: 0xe7c27003,  # bool stored as one byte
        0x6eda8: 0xe1a00005,
        0x6edac: 0xe6ff1076,  # UnicodeString8 length narrowed to uint16
        0x6edb0: 0xe593302c,
        0x713f4: 0xe3a01003,  # UnicodeString8 encoding selector
        0x798f8: 0xe79c4003,  # CoreApi reads per-process singleton
        0x79900: 0xe3540000,
        0x79904: 0x0a000002,  # null singleton enters assert path
        0x656a4: 0xe2801e2f,  # AgentCommon installs CoreApi at agent+0x2f0
        0x656b8: 0xe7841003,
    })
    for site, name in {
        0x9da40: '_ZN4comm12ProxyTrackedC1EPNS_17LifecycleListenerERKNS_11TrackedBase12IdentityArgsERKNS_19ServiceRegistrationENS_14InterfaceStyleE',
        0x9d9bc: '_ZN4comm7CoreApi11getInstanceEv',
        0x713a4: 'pthread_mutex_lock',
    }.items():
        if plt_import(comm, comm.arm_bl_target(site)) != name:
            raise ValueError('Unexpected call boundary at %#x' % site)
    return {
        'comm_sha256': comm.sha256, 'ipl_sha256': ipl.sha256,
        'initialization_diagnostics': inspect_initialization(comm, ipl),
        'symbols': {name: hex(address) for name, address in required.items()},
        'tracked_proxy_bytes': 0x84,
        'initialization': 'AgentCommon::initAgentCommon installs CoreApi; dlopen alone is insufficient',
        'core_api_slots': {'track': '0x10', 'connect': '0x14', 'register_reply': '0x1c'},
        'registration_result': 'Raw native integer returned through r0; result meanings are not assigned here',
        'bool_wire': {'false': '00', 'true': 'ff', 'width_bytes': 1},
        'unicode_string8': {'length_bits': 16, 'encoding_selector': 3,
                            'byte_order_verified': False},
        'scope': 'Pinned static ABI/serializer seams; no registration or Bluetooth execution',
        'runtime_adapter_implemented': True,
        'runtime_adapter_on_unit_verified': False,
    }


def primitive_bytes(comm, kind, value):
    """Execute actual writers with a bounded preallocated host buffer.

    String locking and memcpy use synthetic callbacks; other dependencies are
    rejected. This tests argument bytes only, not a COMM frame or a live client.
    """
    from unicorn import Uc, UC_ARCH_ARM, UC_MODE_ARM, UC_HOOK_CODE
    from unicorn.arm_const import (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2,
                                   UC_ARM_REG_SP, UC_ARM_REG_LR, UC_ARM_REG_PC)
    entries = {'bool': (0x3c7b4, 0x3c8b4), 'u16': (0x3ca34, 0x3cb3c),
               'u32': (0x3bd34, 0x3be4c)}
    text = None
    if kind == 'ascii_string':
        text = value.encode('ascii')
        if len(text) > 19:
            raise ValueError('Only bounded synthetic inline strings are supported')
        entries[kind] = (0x71388, 0x71444)
    elif kind not in entries or not 0 <= value <= 0xffffffff:
        raise ValueError('Unsupported primitive or scalar')
    if kind == 'u16' and value > 0xffff:
        raise ValueError('Scalar exceeds uint16')
    machine = Uc(UC_ARCH_ARM, UC_MODE_ARM)
    machine.mem_map(0, 0xd0000)
    for address, offset, size in comm.segments:
        machine.mem_write(address, comm.raw[offset:offset + size])
    machine.mem_map(0x5000000, 0x10000)
    machine.mem_map(0x6000000, 0x10000)
    serializer, buffer, stop = 0x5000000, 0x5000100, 0x5000200
    # DefaultSerializer state: buffer pointer, cursor, attached mode, capacity.
    machine.mem_write(serializer + 0xc, struct.pack('<4I', buffer, 0, 1, 128))
    start, end = entries[kind]
    if text is not None:
        vtable, string = 0x5000300, 0x5000400
        machine.mem_write(serializer, struct.pack('<I', vtable))
        for slot, target in {0x20: 0x3cb48, 0x24: 0x3b0cc,
                             0x28: 0x3ca34, 0x2c: 0x3b0ec,
                             0x54: 0x3d1bc}.items():
            machine.mem_write(vtable + slot, struct.pack('<I', target))
        machine.mem_write(string + 8, struct.pack('<I', len(text)))
        machine.mem_write(string + 0xc, text + b'\0')
        value = string

    def guard(uc, address, size, unused):
        if text is not None:
            if address in (0x14ee4, 0x14bfc, 0x14bc0):
                if address == 0x14bc0:
                    destination = uc.reg_read(UC_ARM_REG_R0)
                    source = uc.reg_read(UC_ARM_REG_R1)
                    count = uc.reg_read(UC_ARM_REG_R2)
                    if (count > len(text) or not buffer <= destination < buffer + 128 or
                            source != string + 0xc):
                        raise ValueError('Unexpected synthetic string copy')
                    uc.mem_write(destination, bytes(uc.mem_read(source, count)))
                else:
                    uc.reg_write(UC_ARM_REG_R0, 0)
                uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR))
                return
            ranges = [(start, end), (0x6eca8, 0x6eeb4), (0x3b0cc, 0x3b104),
                      (0x3cb48, 0x3cc3c), (0x3ca34, 0x3cb3c), (0x3d1bc, 0x3d2d0)]
            if any(lo <= address < hi for lo, hi in ranges):
                return
        if not start <= address < end:
            raise ValueError('Unexpected primitive dependency at %#x' % address)

    machine.hook_add(UC_HOOK_CODE, guard)
    machine.reg_write(UC_ARM_REG_R0, serializer)
    machine.reg_write(UC_ARM_REG_R1, value)
    machine.reg_write(UC_ARM_REG_SP, 0x600f000)
    machine.reg_write(UC_ARM_REG_LR, stop)
    machine.emu_start(start, stop, count=1000)
    if machine.reg_read(UC_ARM_REG_PC) != stop:
        raise ValueError('Primitive did not return within the instruction limit')
    if machine.mem_read(serializer + 4, 1)[0]:
        raise ValueError('Primitive serializer failed')
    count = struct.unpack('<I', machine.mem_read(serializer + 0x10, 4))[0]
    expected_size = len(text) + 3 if text is not None else {'bool': 1, 'u16': 2, 'u32': 4}[kind]
    if count != expected_size:
        raise ValueError('Unexpected primitive byte count')
    return bytes(machine.mem_read(buffer, count))


def native_uuid_bytes(ipl, value):
    """Execute the real UUID constructor with the helper's AAPCS arguments."""
    import uuid
    from unicorn import Uc, UC_ARCH_ARM, UC_MODE_ARM, UC_HOOK_CODE
    from unicorn.arm_const import (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2,
                                   UC_ARM_REG_R3, UC_ARM_REG_SP, UC_ARM_REG_LR,
                                   UC_ARM_REG_PC)
    fields = uuid.UUID(value).fields
    machine = Uc(UC_ARCH_ARM, UC_MODE_ARM)
    machine.mem_map(0, 0x100000)
    for address, offset, size in ipl.segments:
        machine.mem_write(address, ipl.raw[offset:offset + size])
    out, stack, stop = 0x5000000, 0x600f000, 0x5000100
    machine.mem_map(out, 0x10000)
    machine.mem_map(0x6000000, 0x10000)
    node = fields[5].to_bytes(6, 'big')
    tail = [(fields[3] << 8) | fields[4], *node]
    machine.mem_write(stack, struct.pack('<7I', *tail))
    for register, value in ((UC_ARM_REG_R0, out), (UC_ARM_REG_R1, fields[0]),
                            (UC_ARM_REG_R2, fields[1]), (UC_ARM_REG_R3, fields[2]),
                            (UC_ARM_REG_SP, stack), (UC_ARM_REG_LR, stop)):
        machine.reg_write(register, value)
    def guard(uc, address, size, unused):
        if not 0x1d250 <= address < 0x1d2a8:
            raise ValueError('Unexpected UUID constructor dependency')
    machine.hook_add(UC_HOOK_CODE, guard)
    machine.emu_start(0x1d250, stop, count=100)
    if machine.reg_read(UC_ARM_REG_PC) != stop:
        raise ValueError('UUID constructor did not return')
    return bytes(machine.mem_read(out, 20))


def handoff_argument_bytes(comm, proxy, mode, addresses):
    """Combine original proxy field traversal with original runtime writers."""
    from tools.firmware.emulate_p5092_bt_handoff_proxy import trace
    fields = trace(proxy, mode, addresses)
    if fields['method'] != 8 or fields['serializer_failed']:
        raise ValueError('Unexpected/failed mode encoder trace')
    output = bytearray()
    for operation in fields['operations']:
        if operation[0] == 'finish':
            continue
        kind = {'mode': 'u32', 'count': 'u32', 'null_flag': 'bool',
                'string': 'ascii_string'}[operation[0]]
        output.extend(primitive_bytes(comm, kind, operation[1]))
    return bytes(output)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('libraries', type=Path)
    parser.add_argument('--emulate-primitives', action='store_true',
                        help='Execute bounded scalar writers (requires Unicorn)')
    parser.add_argument('--emulate-handoff', action='store_true',
                        help='Verify synthetic argument payload with captured proxy (requires Unicorn)')
    args = parser.parse_args()
    result = inspect(args.libraries)
    if args.emulate_primitives:
        comm = SavedELF(args.libraries / 'libcomm.so', COMM_HASH)
        result['primitive_vectors'] = {
            'bool_false': primitive_bytes(comm, 'bool', 0).hex(),
            'bool_true': primitive_bytes(comm, 'bool', 1).hex(),
            'mode_carplay_u32': primitive_bytes(comm, 'u32', 2).hex(),
            'count_one_u32': primitive_bytes(comm, 'u32', 1).hex(),
            'string_length_seventeen_u16': primitive_bytes(comm, 'u16', 17).hex(),
            'synthetic_address_string': primitive_bytes(
                comm, 'ascii_string', '02:00:00:00:00:01').hex(),
        }
    if args.emulate_handoff:
        from tools.firmware.emulate_p5092_bt_handoff_proxy import PROXY_HASH
        comm = SavedELF(args.libraries / 'libcomm.so', COMM_HASH)
        proxy = SavedELF(args.libraries / 'factories/libasimmxconnectivity_bluetoothproxy.so',
                         PROXY_HASH)
        result['method_8_argument_payloads'] = {
            'carplay_one_synthetic_address': handoff_argument_bytes(
                comm, proxy, 2, ['02:00:00:00:00:01']).hex(),
            'nothing_empty_array': handoff_argument_bytes(comm, proxy, 0, []).hex(),
            'carplay_null_array': handoff_argument_bytes(comm, proxy, 2, None).hex(),
        }
        result['comm_envelope_or_registration_executed'] = False
    print(json.dumps(result, indent=2))


if __name__ == '__main__':
    main()
