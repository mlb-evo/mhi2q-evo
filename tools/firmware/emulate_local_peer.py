#!/usr/bin/env python3
"""Execute compiled QNX LOCAL_PEEREID branch; getsockopt is a boundary mock.

Option0/3 and struct12 match SDK sys/un.h and actual SDK getpeereid ARM body.
This is not proof that a particular head unit implements this socket option.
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
from tools.firmware.emulate_p5092_si_manager import Machine, OBJECT, STACK, STOP, EXECUTE


def verify(path):
    elf = SavedELF(path, hashlib.sha256(path.read_bytes()).hexdigest())
    dynamic = DynamicELF(elf)
    m = Machine(elf)
    values, length, result = [4242, 0, 17], [12], [0]
    errno_at = OBJECT + 0x100
    def getsockopt():
        fd, level, option, out = m.args()
        length_at = m.get(m.u.reg_read(m.sp))
        assert (fd, level, option, m.get(length_at)) == (42, 0, 3, 12)
        if result[0] >= 0:
            m.u.mem_write(out, struct.pack('<III', *values))
            m.put(length_at, length[0])
        m.ret(result[0])
    callbacks = {'getsockopt': getsockopt, '__get_errno_ptr': lambda: m.ret(errno_at)}
    for at in dynamic.relocations:
        m.put(at, dynamic.relocated_word(at))
    for offset in range(0, dynamic.tags.get(2, 0), 8):
        slot, info = struct.unpack('<II', elf.read(dynamic.tags[23] + offset, 8))
        symbol = dynamic.symbols[info >> 8]
        if symbol['section']:
            m.put(slot, symbol['value'])
            continue
        assert symbol['name'] in callbacks, symbol['name']
        target = EXECUTE + len(m.calls) * 4
        m.put(slot, target); m.calls[target] = callbacks[symbol['name']]
    def call(name, *args):
        return m.run(dynamic.symbol(name)['value'], *args)
    out = OBJECT
    original = bytes.fromhex('070000000800000009000000')
    cases = []
    for label, pid, uid, gid, size, status, expected in (
            ('valid', 4242, 0, 17, 12, 0, 1),
            ('positive_option_success', 4242, 0, 17, 12, 1, 1),
            ('unsupported', 4242, 0, 17, 12, -1, 0),
            ('short_structure', 4242, 0, 17, 8, 0, 0),
            ('zero_pid', 0, 0, 17, 12, 0, 0),
            ('negative_pid', 0xffffffff, 0, 17, 12, 0, 0),
            ('unknown_uid', 4242, 0xffffffff, 17, 12, 0, 0),
            ('unknown_gid', 4242, 0, 0xffffffff, 12, 0, 0)):
        values[:] = [pid, uid, gid]; length[0] = size; result[0] = status
        m.u.mem_write(out, original)
        assert call('cp_local_peer_read', 42, out) == expected, label
        assert bytes(m.u.mem_read(out, 12)) == (struct.pack('<III', *values) if expected else original)
        stage_at = OBJECT + 0x200
        m.put(stage_at, 0)
        m.u.mem_write(out, original)
        assert call('cp_local_peer_read_diagnostic', 42, out, stage_at) == expected, label
        stages = {'unsupported': 'peer_socket_option', 'short_structure': 'peer_option_length',
                  'zero_pid': 'peer_kernel_pid', 'negative_pid': 'peer_kernel_pid',
                  'unknown_uid': 'peer_kernel_uid', 'unknown_gid': 'peer_kernel_gid'}
        tag = m.get(stage_at)
        assert (bytes(m.u.mem_read(tag, 64)).split(b'\0')[0].decode() if tag else None) == stages.get(label), label
        assert bytes(m.u.mem_read(out, 12)) == (struct.pack('<III', *values) if expected else original)
        cases.append(label)
    values[:] = [4242, 0, 17]; length[0] = 12; result[0] = 0
    assert call('cp_local_peer_matches', 42, 4242, 0) == 1
    assert call('cp_local_peer_matches', 42, 4243, 0) == 0
    assert call('cp_local_peer_matches', 42, 4242, 1) == 0
    return {'qnx_credential_abi': {'level': 0, 'option': 3, 'bytes': 12}, 'cases': cases,
            'wrong_pid_uid_refused': True, 'scope': __doc__, 'oracle_sha256': elf.sha256}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('oracle', type=Path)
    args = parser.parse_args()
    print(json.dumps(verify(args.oracle), indent=2))
