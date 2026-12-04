#!/usr/bin/env python3
"""Execute the compiled support binder against saved SI/libutil in local ARM.

Only dlsym/memcpy/memcmp/memset are mocked; no native object/query API is called
by this constructor-stage binder. This validates gates and assigned ABI pointers,
not loader behavior or runtime Unicode/MD5 operations (covered separately).
"""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from scripts.generate_si_support_fingerprint import UTIL_SYMBOLS
from tools.firmware.emulate_p5092_si_manager import Machine, OBJECT, EXECUTE, STACK, STOP
from tools.firmware.inspect_p5092_si_context import SI_HASH
from tools.firmware.inspect_p5092_loader import UTIL
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.inspect_p5092_comm_runtime import DynamicELF


def verify(si_path, util_path, oracle_path):
    si, util = SavedELF(si_path, SI_HASH), SavedELF(util_path, UTIL)
    digest = hashlib.sha256(oracle_path.read_bytes()).hexdigest()
    oracle = SavedELF(oracle_path, digest)
    dynamic, native = DynamicELF(oracle), DynamicELF(util)
    m = Machine(si, util)
    m.u.mem_map(0x1000000, 0x10000)
    for address, offset, size in oracle.segments:
        m.u.mem_write(address, oracle.raw[offset:offset + size])
    skew, singleton = [False], [0x1c5910]

    def dlsym():
        handle, name, _, unused = m.args()
        name = bytes(m.u.mem_read(name, 160)).split(b'\0')[0].decode('ascii')
        if name == '_ZN10smartphone31CSmartphoneIntegratorController11s_pInstanceE':
            m.ret(singleton[0])
        else:
            assert handle == 0xbeef and name in UTIL_SYMBOLS, name
            m.ret(native.symbol(name)['value'] + (4 if skew[0] and name == UTIL_SYMBOLS[1] else 0))

    def memcpy():
        dest, source, size, _ = m.args()
        m.u.mem_write(dest, bytes(m.u.mem_read(source, size)))
        m.ret(dest)

    def memcmp():
        a, b, size, _ = m.args()
        m.ret(int(bytes(m.u.mem_read(a, size)) != bytes(m.u.mem_read(b, size))))

    def memset():
        dest, value, size, _ = m.args()
        m.u.mem_write(dest, bytes([value & 255]) * size)
        m.ret(dest)

    externals = {'dlsym': dlsym, 'memcpy': memcpy, 'memcmp': memcmp, 'memset': memset}
    for address in dynamic.relocations:
        m.put(address, dynamic.relocated_word(address))
    for at in range(0, dynamic.tags.get(2, 0), 8):
        slot, info = struct.unpack('<II', oracle.read(dynamic.tags[23] + at, 8))
        assert info & 255 == 22
        symbol = dynamic.symbols[info >> 8]
        assert not symbol['section'] and symbol['name'] in externals
        target = EXECUTE + len(m.calls) * 4
        m.put(slot, target)
        m.calls[target] = externals[symbol['name']]
    prepare = dynamic.symbol('si_p5092_support_prepare')['value']

    def run():
        m.u.reg_write(m.sp, STACK)
        m.u.reg_write(m.lr, STOP)
        for reg, value in zip(m.regs, (OBJECT, 0xbeef)):
            m.u.reg_write(reg, value)
        m.u.emu_start(prepare, STOP, count=100000)
        assert m.u.reg_read(m.pc) == STOP
        return m.u.reg_read(m.regs[0])

    # Singleton instance deliberately absent: binding must not dereference it.
    m.put(0x1c5910, 0)
    assert run() == 1
    values = struct.unpack('<11I', bytes(m.u.mem_read(OBJECT, 44)))
    expected = tuple(native.symbol(UTIL_SYMBOLS[i])['value'] for i in (0,)) + (
        0x13a288, 0x13a800, native.symbol(UTIL_SYMBOLS[1])['value']) + tuple(
        native.symbol(UTIL_SYMBOLS[i])['value'] for i in (2, 3, 4, 5)) + (0x16a348, 0x1693b0,
            native.symbol(UTIL_SYMBOLS[6])['value'])
    assert values == expected
    rejected = []
    for kind in ('singleton', 'si_body', 'util_body', 'util_offset'):
        m.u.mem_write(OBJECT, b'\xa5' * 44)
        if kind == 'singleton': singleton[0] += 4
        if kind == 'si_body': m.put(0x13a2c0, si.word(0x13a2c0) ^ 1)
        if kind == 'util_body':
            address = native.symbol(UTIL_SYMBOLS[4])['value'] + 40
            m.put(address, util.word(address) ^ 1)
        if kind == 'util_offset': skew[0] = True
        assert run() == 0 and bytes(m.u.mem_read(OBJECT, 44)) == b'\xa5' * 44
        singleton[0] = 0x1c5910
        m.put(0x13a2c0, si.word(0x13a2c0))
        if kind == 'util_body': m.put(address, util.word(address))
        skew[0] = False
        rejected.append(kind)
    return {'si_sha256': SI_HASH, 'util_sha256': UTIL, 'oracle_sha256': digest,
            'constructor_without_instance': 'PASS', 'assigned_native_pointers': list(values),
            'unchanged_output_rejections': rejected, 'runtime_native_calls': 'NONE'}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('si', type=Path)
    parser.add_argument('util', type=Path)
    parser.add_argument('oracle', type=Path)
    parser.add_argument('--output', type=Path)
    args = parser.parse_args()
    rendered = json.dumps(verify(args.si, args.util, args.oracle), indent=2) + '\n'
    if args.output:
        args.output.write_text(rendered)
    print(rendered, end='')
