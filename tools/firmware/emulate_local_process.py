#!/usr/bin/env python3
"""Execute compiled QNX credentials/birth with SDK-typed procfs INFO boundary mocks.

This verifies structure/command usage and rejection paths, not HU procfs support.
Real process credentials/birth and positive setter behavior also have host OS tests.
"""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import sys
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.inspect_p5092_comm_runtime import DynamicELF
from tools.firmware.emulate_p5092_si_manager import Machine, OBJECT, EXECUTE, STACK, STOP


def verify(path):
    elf = SavedELF(path, hashlib.sha256(path.read_bytes()).hexdigest())
    dynamic, m = DynamicELF(elf), Machine(elf)
    errno_at = OBJECT + 0x3000

    def cstring(at):
        return bytes(m.u.mem_read(at, 128)).split(b'\0')[0]

    def copy():
        a, b, n, _ = m.args()
        m.u.mem_write(a, bytes(m.u.mem_read(b, n)))
        m.ret(a)

    def fill():
        a, b, n, _ = m.args()
        m.u.mem_write(a, bytes([b & 255]) * n)
        m.ret(a)

    def search():
        a, b, n, _ = m.args()
        found = bytes(m.u.mem_read(a, n)).find(bytes([b & 255]))
        m.ret(0 if found < 0 else a + found)

    def format_path():
        out, capacity, fmt, pid = m.args()
        assert cstring(fmt) == b'/proc/%ld/%s' and pid == 4242
        leaf = cstring(m.get(m.u.reg_read(m.sp)))
        assert leaf == b'as'
        value = b'/proc/4242/as'
        assert len(value) < capacity
        m.u.mem_write(out, value + b'\0')
        m.ret(len(value))

    def peer():
        fd, level, option, out = m.args()
        assert fd == 9 and level == 0 and option == 3
        m.u.mem_write(out, struct.pack('<III', 4242, 0, 17))
        m.ret()

    callbacks = {'memcpy': copy, 'memset': fill, 'memchr': search,
                 'strlen': lambda: m.ret(len(cstring(m.args()[0]))),
                 'strcmp': lambda: m.ret(int(cstring(m.args()[0]) != cstring(m.args()[1]))),
                 'snprintf': format_path,
                 'open': lambda: m.ret(42), 'close': lambda: m.ret(),
                 'fcntl': lambda: m.ret(7 if m.args()[1] == 2 else 0),
                 'getsockopt': peer, '__get_errno_ptr': lambda: m.ret(errno_at),
                 'devctl': lambda: m.u.reg_write(m.pc, dynamic.symbol('cp_process_fixture_devctl')['value'])}
    for at in dynamic.relocations:
        m.put(at, dynamic.relocated_word(at))
    for offset in range(0, dynamic.tags.get(2, 0), 8):
        slot, info = struct.unpack('<II', elf.read(dynamic.tags[23] + offset, 8))
        item = dynamic.symbols[info >> 8]
        if item['section']:
            m.put(slot, item['value'])
        else:
            assert item['name'] in callbacks, item['name']
            target = EXECUTE + len(m.calls) * 4
            m.put(slot, target)
            m.calls[target] = callbacks[item['name']]

    def call(name, *args):
        m.u.reg_write(m.sp, STACK)
        m.u.reg_write(m.lr, STOP)
        for reg, value in zip(m.regs, args):
            m.u.reg_write(reg, value)
        # Bounded malformed env/path cases intentionally scan up to 1024 words.
        m.u.emu_start(dynamic.symbol(name)['value'], STOP, count=1000000)
        assert m.u.reg_read(m.pc) == STOP, name
        return m.u.reg_read(m.regs[0])

    out = OBJECT
    size = call('cp_process_fixture_reset', 0)
    sentinel = b'\x77' * size
    cases = []
    scenarios = ('valid', 'birth_changed', 'uid_changed', 'wrong_pid',
                 'devctl_error', 'gid_changed', 'zero_birth')
    for mode, label in enumerate(scenarios):
        call('cp_process_fixture_reset', mode)
        m.u.mem_write(out, sentinel)
        expected = int(mode == 0)
        assert call('cp_process_identity_read', 4242, out) == expected, label
        if expected:
            assert call('cp_process_fixture_check', out) == 1, bytes(m.u.mem_read(out, 80)).hex()
        else:
            assert bytes(m.u.mem_read(out, size)) == sentinel, label
        call('cp_process_fixture_reset', mode)
        stage_at = OBJECT + 0x2f00
        m.put(stage_at, 0)
        m.u.mem_write(out, sentinel)
        assert call('cp_process_identity_read_diagnostic', 4242, out, stage_at) == expected, label
        tag = m.get(stage_at)
        expected_stage = None if expected else ('process_info_before' if mode == 4
                                                else 'process_snapshot')
        assert (cstring(tag).decode() if tag else None) == expected_stage, label
        if not expected:
            assert bytes(m.u.mem_read(out, size)) == sentinel, label
        cases.append(label)
    call('cp_process_fixture_reset', 0)
    assert call('cp_local_peer_identity', 9, 0, out) == 1
    call('cp_process_fixture_reset', 0)
    m.u.mem_write(out, sentinel)
    assert call('cp_local_peer_identity', 9, 1, out) == 0
    assert bytes(m.u.mem_read(out, size)) == sentinel
    return {'qnx_process_cases': cases, 'wrong_uid_refused': True, 'no_executable_queries': True,
            'positive_setter_success': True, 'scope': __doc__}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('oracle', type=Path)
    args = parser.parse_args()
    print(json.dumps(verify(args.oracle), indent=2))
