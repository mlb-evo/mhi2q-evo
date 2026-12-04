#!/usr/bin/env python3
"""Execute compiled Unicode adapter and saved libutil utf8/destructor, offline.

Only memcpy, mutex and atomic primitives are mocked. Source references retain
their own lifetime; the actual destructor must undo the temporary's increment.
No phone identity or first-wireless-device claim is made by these vectors.
"""
import argparse
import hashlib
import json
from pathlib import Path
import sys
import struct

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.emulate_p5092_si_manager import Machine, OBJECT, EVENT, SHARED, REGISTRY, EXECUTE, MEMORY
from tools.firmware.inspect_p5092_comm_runtime import DynamicELF
from tools.firmware.inspect_p5092_loader import UTIL
from tools.firmware.inspect_p5092_wireless_path import SavedELF


def verify(util_path, oracle_path):
    util = SavedELF(util_path, UTIL)
    digest = hashlib.sha256(oracle_path.read_bytes()).hexdigest()
    oracle = SavedELF(oracle_path, digest)
    results = []
    vectors = [(b'', True, 128, True), (b'HMI Display', True, 128, True),
               ('Экран 🚗'.encode(), False, 128, True),
               (b'02:00:00:00:00:01', False, 18, True),
               (b'x' * 128, False, 128, False), (b'a\0b', True, 128, False),
               (b'\xc0\xaf', True, 128, False), (b'\xed\xa0\x80', True, 128, False)]
    for value, inline, capacity, expected in vectors:
        m = Machine(util)
        dynamic = DynamicELF(util)
        for slot in dynamic.relocations:
            try:
                m.put(slot, dynamic.relocated_word(slot))
            except ValueError as error:
                if 'External relocation' not in str(error):
                    raise
        m.u.mem_map(0x1000000, 0x200000)
        for address, offset, size in oracle.segments:
            m.u.mem_write(address, oracle.raw[offset:offset + size])
        compiled = DynamicELF(oracle)

        def copy():
            target, source, count, _ = m.args()
            m.u.mem_write(target, bytes(m.u.mem_read(source, count)))
            m.ret(target)

        for slot in compiled.relocations:
            m.put(slot, compiled.relocated_word(slot))
        for at in range(0, compiled.tags.get(2, 0), 8):
            slot, info = struct.unpack('<II', oracle.read(compiled.tags[23] + at, 8))
            symbol = compiled.symbols[info >> 8]
            assert symbol['name'] == 'memcpy' and not symbol['section'], symbol
            m.put(slot, EXECUTE)
            m.calls[EXECUTE] = copy
        ref, raw, output, length, api = SHARED, REGISTRY, EVENT, EVENT + 512, OBJECT + 256
        m.put(OBJECT + 4, 256)  # The field that the previous adapter misread.
        m.put(OBJECT + 8, len(value))
        if inline:
            assert len(value) < 16
            raw = OBJECT + 12
        else:
            m.u.mem_write(OBJECT + 6, b'\x01')
            m.put(OBJECT + 12, ref)
            m.put(OBJECT + 16, len(value) + 1)
            m.put(ref, raw)
            m.put(ref + 4, 1)
        m.u.mem_write(raw, value + b'\xa5')
        destroyed = []

        def atomic(delta):
            address, count, _, _ = m.args()
            assert address == ref + 4 and count == 1
            old = m.get(address)
            m.put(address, old + delta)
            m.ret(old)

        m.calls[0x290ec] = lambda: m.ret()  # pthread mutex lock
        m.calls[0x28b10] = lambda: m.ret()  # mutex unlock primitive
        m.calls[0x2a0e8] = lambda: m.ret()  # mutex initialization primitive
        m.calls[0x28dbc] = lambda: m.ret()  # mutex destruction primitive
        m.calls[0x2929c] = lambda: atomic(1)
        m.calls[0x28a5c] = lambda: atomic(-1)
        m.calls[0x28ab0] = copy
        utf8 = dynamic.symbol('_ZNK4util14UnicodeString84utf8Ev')['value']
        destructor = dynamic.symbol('_ZN4util14UnicodeString8D1Ev')['value']
        # Trace destructor entry without replacing its instructions.
        from unicorn import UC_HOOK_CODE
        m.u.hook_add(UC_HOOK_CODE, lambda uc, at, size, ctx: destroyed.append(at)
                     if at == destructor else None)
        m.put(api, utf8)
        m.put(api + 4, destructor)
        m.u.mem_write(output, b'?' * 128)
        m.put(length, 999)
        # Fifth AAPCS argument is on the stack; Machine.run restores SP there.
        from tools.firmware.emulate_p5092_si_manager import STACK
        m.put(STACK, length)
        result = m.run(compiled.symbol('wcp_unicode_copy')['value'], api, OBJECT, output, capacity)
        assert bool(result) == expected
        assert len(destroyed) == 1
        if not inline:
            assert m.get(ref + 4) == 1, 'Temporary reference leaked or source released'
        if expected:
            assert m.get(length) == len(value)
            assert bytes(m.u.mem_read(output, len(value) + 1)) == value + b'\0'
        else:
            assert m.get(length) == 999 and bytes(m.u.mem_read(output, 128)) == b'?' * 128
        results.append({'input_hex': value.hex(), 'inline': inline, 'accepted': expected,
                        'actual_destructor': True})
    return {'status': 'PASS', 'util_sha256': UTIL, 'oracle_sha256': digest, 'vectors': results,
            'scope': 'Saved ARM utf8/destructor and compiled adapter; OS primitives mocked; no HU'}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('util', type=Path)
    parser.add_argument('oracle', type=Path)
    parser.add_argument('--output', type=Path)
    args = parser.parse_args()
    rendered = json.dumps(verify(args.util, args.oracle), indent=2) + '\n'
    if args.output:
        args.output.write_text(rendered)
    print(rendered, end='')
