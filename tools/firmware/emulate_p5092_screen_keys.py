#!/usr/bin/env python3
"""Compare saved P5092 screen derivation ARM with synthetic host vectors.

Execute salt construction/hash input ordering/truncation. SHA512/libc calls
are explicit mocks; no HU, phone or real media key is accessed.
"""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import subprocess
import sys
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.inspect_p5092_airplay import EXPECTED_SHA256
from tools.firmware.inspect_p5092_loader import plt_import
from tools.firmware.emulate_p5092_si_manager import Machine, OBJECT, STACK, STOP

FOR_SCREEN = 0x2d5fc
DERIVE = 0x2d518
CALLS = {'print': (0x1a6e0, 'ASPrintF'), 'init': (0x191a4, 'SHA512_Init_compat'),
         'update': (0x1909c, 'SHA512_Update_compat'), 'final': (0x1b3e8, 'SHA512_Final_compat'),
         'copy': (0x18e5c, 'memcpy'), 'free': (0x1b3dc, 'free'),
         'derive': (0x18d54, 'AirPlay_DeriveAESKeySHA512')}
STREAM_IDS = (0, 1, 77, 2**32 + 1, 2**63, 2**64 - 1)


def verify(path, host):
    elf = SavedELF(path, EXPECTED_SHA256)
    for address, expected in CALLS.values():
        assert plt_import(elf, address) == expected
    machine = Machine(elf)
    hashes, allocations = {}, {}
    heap = [OBJECT + 0x6000]
    observed = []

    def string(address):
        return bytes(machine.u.mem_read(address, 80)).split(b'\0')[0]

    def print_string():
        dest, fmt, prefix, unused = machine.args()
        assert string(fmt) == b'%s%llu'
        low, high = struct.unpack('<II', bytes(machine.u.mem_read(machine.u.reg_read(machine.sp), 8)))
        data = string(prefix) + str(low | (high << 32)).encode('ascii')
        address = heap[0]
        heap[0] += 64
        machine.u.mem_write(address, data + b'\0')
        machine.put(dest, address)
        allocations[address] = len(data)
        observed.append(data)
        machine.ret(len(data))

    def init():
        hashes[machine.args()[0]] = hashlib.sha512()
        machine.ret(1)

    def update():
        context, p, size, _ = machine.args()
        hashes[context].update(bytes(machine.u.mem_read(p, size)))
        machine.ret(1)

    def final():
        out, context, _, _ = machine.args()
        machine.u.mem_write(out, hashes.pop(context).digest())
        machine.ret(1)

    def copy():
        out, p, size, _ = machine.args()
        machine.u.mem_write(out, bytes(machine.u.mem_read(p, size)))
        machine.ret(out)

    def free():
        address = machine.args()[0]
        if address:
            size = allocations.pop(address)
            assert bytes(machine.u.mem_read(address, size)) == bytes(size), 'salt not wiped'
        machine.ret()

    machine.calls.update({CALLS['print'][0]: print_string, CALLS['init'][0]: init,
                          CALLS['update'][0]: update, CALLS['final'][0]: final,
                          CALLS['copy'][0]: copy, CALLS['free'][0]: free,
                          CALLS['derive'][0]: lambda: machine.u.reg_write(machine.pc, DERIVE)})
    master = bytes(range(16))
    source, key, iv = OBJECT, OBJECT + 0x100, OBJECT + 0x200
    machine.u.mem_write(source, master)
    for stream in STREAM_IDS:
        heap[0] = OBJECT + 0x6000
        machine.u.reg_write(machine.sp, STACK)
        machine.u.reg_write(machine.lr, STOP)
        machine.put(STACK, key)
        machine.put(STACK + 4, iv)
        for register, value in zip(machine.regs, (source, 16, stream & 0xffffffff, stream >> 32)):
            machine.u.reg_write(register, value)
        machine.u.emu_start(FOR_SCREEN, STOP, count=100000)
        assert machine.u.reg_read(machine.pc) == STOP and not allocations
        expected_salts = [(prefix + str(stream)).encode('ascii')
                          for prefix in ('AirPlayStreamKey', 'AirPlayStreamIV')]
        assert observed[-2:] == expected_salts
        expected = [hashlib.sha512(salt + master).digest()[:16] for salt in expected_salts]
        assert bytes(machine.u.mem_read(key, 16)) == expected[0]
        assert bytes(machine.u.mem_read(iv, 16)) == expected[1]
        if host:
            actual = subprocess.check_output([str(host.resolve()), str(stream)], text=True).split()
            assert actual == [value.hex() for value in expected]
    return {'sha256': elf.sha256, 'synthetic_stream_ids': list(STREAM_IDS),
            'arm_salts_hash_order_truncation': 'passed', 'salt_wiping': 'passed',
            'host_comparison': 'passed' if host else 'not requested',
            'mocked': ['ASPrintF/free/memcpy', 'SHA512 via hashlib'], 'hu_access': 'none'}


def verify_compiled(path):
    from tools.firmware.inspect_p5092_comm_runtime import DynamicELF
    from tools.firmware.emulate_p5092_si_manager import EXECUTE
    elf = SavedELF(path, hashlib.sha256(path.read_bytes()).hexdigest())
    dynamic = DynamicELF(elf)
    machine = Machine(elf)

    def external(name):
        dest, second, third, fourth = machine.args()
        if name == 'memcpy':
            machine.u.mem_write(dest, bytes(machine.u.mem_read(second, third)))
            machine.ret(dest)
        elif name == 'memset':
            machine.u.mem_write(dest, bytes([second & 255]) * third)
            machine.ret(dest)
        elif name == 'snprintf':
            fmt = bytes(machine.u.mem_read(third, 16)).split(b'\0')[0]
            assert fmt == b'%s%llu'
            prefix = bytes(machine.u.mem_read(fourth, 40)).split(b'\0')[0]
            low, high = struct.unpack('<II', bytes(machine.u.mem_read(machine.u.reg_read(machine.sp), 8)))
            data = prefix + str(low | (high << 32)).encode('ascii')
            assert len(data) < second
            machine.u.mem_write(dest, data + b'\0')
            machine.ret(len(data))
        else:
            raise AssertionError('Unexpected compiled crypto call: ' + name)

    def target(name):
        address = EXECUTE + len(machine.calls) * 4
        machine.calls[address] = lambda name=name: external(name)
        return address

    unexercised_copy_cells = []
    for address, (kind, index) in dynamic.relocations.items():
        symbol = dynamic.symbols[index]
        if kind == 20:  # R_ARM_COPY: unexercised libc cells, not hash state.
            assert symbol['name'] in ('errno', '_Tolotab', '_Ctype') and symbol['size'] == 4
            unexercised_copy_cells.append(symbol['name'])
            machine.put(address, 0)
        elif kind in (2, 21) and not symbol['section']:
            machine.put(address, target(symbol['name']) + (elf.word(address) if kind == 2 else 0))
        else:
            machine.put(address, dynamic.relocated_word(address))
    for offset in range(0, dynamic.tags.get(2, 0), 8):
        slot, info = struct.unpack('<II', elf.read(dynamic.tags[23] + offset, 8))
        assert info & 255 == 22
        symbol = dynamic.symbols[info >> 8]
        machine.put(slot, symbol['value'] if symbol['section'] else target(symbol['name']))
    source, key, iv = OBJECT, OBJECT + 0x100, OBJECT + 0x200
    master = bytes(range(16))
    machine.u.mem_write(source, master)
    for stream in STREAM_IDS:
        machine.u.reg_write(machine.sp, STACK)
        machine.u.reg_write(machine.lr, STOP)
        machine.put(STACK, key)
        machine.put(STACK + 4, iv)
        # AAPCS aligns the uint64 second argument in r2/r3, leaving r1 unused.
        for register, value in zip(machine.regs, (source, 0, stream & 0xffffffff, stream >> 32)):
            machine.u.reg_write(register, value)
        machine.u.emu_start(dynamic.symbol('wired_screen_derive')['value'], STOP, count=1000000)
        assert machine.u.reg_read(machine.pc) == STOP and machine.u.reg_read(machine.regs[0]) == 1
        for out, prefix in ((key, 'AirPlayStreamKey'), (iv, 'AirPlayStreamIV')):
            expected = hashlib.sha512((prefix + str(stream)).encode('ascii') + master).digest()[:16]
            assert bytes(machine.u.mem_read(out, 16)) == expected
    return {'sha256': elf.sha256, 'compiled_arm_sha512': 'executed, not mocked',
            'vectors': len(STREAM_IDS), 'mocked': ['snprintf', 'memory operations'],
            'unexercised_copy_cells': unexercised_copy_cells}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('library', type=Path)
    parser.add_argument('--host', type=Path)
    parser.add_argument('--qnx-probe', type=Path)
    args = parser.parse_args()
    result = verify(args.library, args.host)
    if args.qnx_probe:
        result['compiled'] = verify_compiled(args.qnx_probe)
    print(json.dumps(result, indent=2))
