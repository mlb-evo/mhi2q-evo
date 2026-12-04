#!/usr/bin/env python3
"""Saved smartphone reply stub/lifecycle dispatch into compiled private receiver.

Offline only. Serializer readers, tracing/string glue, metadata decode, mutex
and logger are mocks. Native broker/registration/closure does not run here.
"""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.emulate_p5092_si_manager import Machine, OBJECT, STACK, STOP, EXECUTE
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.inspect_p5092_comm_runtime import DynamicELF, COMM_HASH

FACTORY_HASH = '5d078280d0fa1b0c872eebe87484d3be7d7f4ec79323c9bb6c428cc74467df52'
REPLY_SWITCH = 0xc0d0
DISPATCH_FINISH = 0xc1e8
LIFECYCLE_BASE = 0x4000000
LIFECYCLE_NOTIFY = 0x909fc


def verify(factory_path, comm_path, oracle_path):
    from unicorn.arm_const import UC_ARM_REG_R4, UC_ARM_REG_R5, UC_ARM_REG_R6, UC_ARM_REG_R7
    factory = SavedELF(factory_path, FACTORY_HASH)
    comm = SavedELF(comm_path, COMM_HASH)
    oracle = SavedELF(oracle_path, hashlib.sha256(oracle_path.read_bytes()).hexdigest())
    dynamic = DynamicELF(oracle)
    m = Machine(factory)
    m.u.mem_map(0x1000000, 0x20000)
    for va, offset, size in oracle.segments:
        m.u.mem_write(va, oracle.raw[offset:offset + size])
    m.u.mem_map(LIFECYCLE_BASE, 0x100000)
    m.u.mem_write(LIFECYCLE_BASE + LIFECYCLE_NOTIFY, comm.read(LIFECYCLE_NOTIFY, 0x54))
    thread = [42]
    def copy():
        a, b, n, _ = m.args()
        m.u.mem_write(a, bytes(m.u.mem_read(b, n)))
        m.ret(a)
    def fill():
        a, b, n, _ = m.args()
        m.u.mem_write(a, bytes([b & 255]) * n)
        m.ret(a)
    external = {'memcpy': copy, 'memset': fill,
                'pthread_self': lambda: m.ret(thread[0]),
                'pthread_equal': lambda: m.ret(int(m.args()[0] == m.args()[1])),
                'pthread_mutex_init': lambda: m.ret(), 'pthread_mutex_lock': lambda: m.ret(),
                'pthread_mutex_unlock': lambda: m.ret(), 'cp_log_printf': lambda: m.ret(), 'cp_log_puts': lambda: m.ret()}
    for address in dynamic.relocations:
        m.put(address, dynamic.relocated_word(address))
    for at in range(0, dynamic.tags.get(2, 0), 8):
        slot, info = struct.unpack('<II', oracle.read(dynamic.tags[23] + at, 8))
        symbol = dynamic.symbols[info >> 8]
        if symbol['section']:
            m.put(slot, symbol['value'])
        else:
            assert symbol['name'] in external, symbol['name']
            target = EXECUTE + len(m.calls) * 4
            m.put(slot, target)
            m.calls[target] = external[symbol['name']]
    def run(name, *args):
        return m.run(dynamic.symbol(name)['value'], *args)
    life, event = OBJECT + 0x4000, OBJECT + 0x4100
    stub, reader, reader_vtable = OBJECT, OBJECT + 0x400, OBJECT + 0x800
    assert run('si_reply_arm_initialize', life) == 1
    reply = run('si_reply_arm_interface')
    listener = run('si_reply_arm_lifecycle')
    m.put(life + 0x18, listener)
    m.put(event, 1)
    m.run(LIFECYCLE_BASE + LIFECYCLE_NOTIFY, life, event)
    run('si_reply_arm_drain')
    def status():
        run('si_reply_arm_status', OBJECT + 0x2000)
        return struct.unpack('<7I', m.u.mem_read(OBJECT + 0x2000, 28))
    assert status()[:4] == (1, 2, 2, 0)  # APP_STATE kind2, PROXY_STARTED2.
    m.put(stub + 4, reply)
    m.put(stub + 0x18, reader)
    m.put(reader, reader_vtable)
    payload = [b'']
    def read_value(size):
        assert m.args()[0] == reader and len(payload[0]) >= size
        destination = m.args()[1]
        value = int.from_bytes(payload[0][:size], 'big')
        payload[0] = payload[0][size:]
        m.u.mem_write(destination, value.to_bytes(size, 'little'))
        m.ret()
    for offset, width in ((0x18, 1), (0x24, 2), (0x2c, 4)):
        target = EXECUTE + 0x100 + offset
        m.put(reader_vtable + offset, target)
        m.calls[target] = lambda width=width: read_value(width)
    for address in (0x2054, 0x1e8c, 0xb2f0):
        m.calls[address] = lambda: m.ret()
    # Metadata SharedPtr decode is deliberately outside this scalar ABI check.
    def metadata_decode():
        m.u.mem_write(STACK + 0xc4, bytes(12))
        payload[0] = b''
        m.u.reg_write(m.pc, 0xc6e8)
    m.calls[0xc5d8] = metadata_decode
    m.calls[0x1f70] = lambda: m.ret()
    m.calls[DISPATCH_FINISH] = lambda: m.u.reg_write(m.pc, STOP)
    m.calls[0xc20c] = lambda: m.u.reg_write(m.pc, STOP)
    def dispatch(method, wire):
        payload[0] = wire
        m.put(STACK + 0x14, method)
        m.u.reg_write(UC_ARM_REG_R4, 0xe728)
        m.u.reg_write(UC_ARM_REG_R5, stub)
        m.u.reg_write(UC_ARM_REG_R6, OBJECT + 0xc00)
        m.u.reg_write(UC_ARM_REG_R7, reader)
        m.run(REPLY_SWITCH)
        assert not payload[0], (method, payload[0])
    results = []
    # Independent literal native RPC IDs/serialized arguments and expected kind/payload.
    vectors = ((14, b'\0\0\0\1', 2, 5, 0),
               (21, b'\x80\x01\0\0\0\1', 1, 0xffff8001, 1),
               (7, b'\1', 5, 1, 0), (18, b'', 17, 0, 0), (25, b'', 18, 0, 0))
    for method, wire, kind, first, second in vectors:
        before = status()[0]
        thread[0] = 99
        dispatch(method, wire)
        thread[0] = 42
        run('si_reply_arm_drain')
        after = status()
        assert after[:4] == (before + 1, kind, first, second), (method, after)
        results.append({'rpc': method, 'kind': kind, 'first': first, 'second': second})
    before = status()[0]
    dispatch(22, b'')
    run('si_reply_arm_drain')
    assert status()[0] == before and status()[4] == 1
    dispatch(99, b'')
    run('si_reply_arm_drain')
    assert status()[0] == before
    dispatch(14, b'\0\0\0\1')  # Queued positive report before native lifecycle loss.
    m.put(event, 0)
    m.run(LIFECYCLE_BASE + LIFECYCLE_NOTIFY, life, event)
    run('si_reply_arm_drain')
    assert status()[:4] == (before + 1, 16, 0, 0)  # CHILD_PROXY_LOST, no setup ACK.
    run('si_reply_arm_retire')
    dispatch(21, b'\x80\x01\0\0\0\1')
    run('si_reply_arm_drain')
    assert status()[0] == before + 1
    return {'factory_sha256': factory.sha256, 'comm_sha256': comm.sha256,
            'compiled_receiver_and_queue': 'PASS', 'reply_rpc_vectors': results,
            'metadata_callback_only_decode_mocked': True, 'unknown_rpc_99_ignored': True,
            'native_lifecycle_loss_rejects_queued_setup_ack': True,
            'retired_source_rejects_late_watchdog': True,
            'mocked': ['serializer readers', 'tracing and strings', 'metadata decode',
                       'mutex/thread ids', 'logger'], 'native_registration_and_closure': False}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('factory', type=Path)
    parser.add_argument('comm', type=Path)
    parser.add_argument('oracle', type=Path)
    args = parser.parse_args()
    print(json.dumps(verify(args.factory, args.comm, args.oracle), indent=2))
