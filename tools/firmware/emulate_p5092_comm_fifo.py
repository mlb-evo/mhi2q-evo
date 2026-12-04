#!/usr/bin/env python3
"""Execute saved COMM ordinary enqueue and thread-loop dequeue list operations.

Offline synthetic AO/list initialization only. Mutex/condition, allocation,
SharedPtr and node deletion are mocks; queue links are changed by saved ARM.
No running worker, broker/RPC lifetime or concurrent scheduling is proved.
"""
import argparse
import json
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.inspect_p5092_comm_runtime import DynamicELF, COMM_HASH
from tools.firmware.emulate_p5092_si_manager import Machine, OBJECT, STACK, STOP

ENQUEUE = 0x4e620
ENQUEUE_WITH_PRIORITY = 0x4e7c4
DEQUEUE = 0x4ea24
AFTER_DEQUEUE = 0x4ea70


def verify(path):
    from unicorn.arm_const import UC_ARM_REG_R4, UC_ARM_REG_R6, UC_ARM_REG_R8
    comm = SavedELF(path, COMM_HASH)
    dynamic = DynamicELF(comm)
    assert dynamic.symbol('_ZN4comm12ActiveObject5enqueERKN4util9SharedPtrINS_17ActiveObjectEventENS1_20SharedPtrDefaultBaseEEE')['value'] == ENQUEUE
    assert dynamic.symbol('_ZN4comm12ActiveObject5enqueERKN4util9SharedPtrINS_17ActiveObjectEventENS1_20SharedPtrDefaultBaseEEEb')['value'] == ENQUEUE_WITH_PRIORITY
    m = Machine(comm)
    ao, shared = OBJECT, OBJECT + 0x500
    begin, end = ao + 0xd8, ao + 0xe4
    m.put(ao + 0xdc, end)
    m.put(ao + 0xec, begin)
    events = [OBJECT + 0x1000 + n * 0x100 for n in range(3)]
    nodes, deleted = [], []
    def allocate():
        assert m.args()[0] == 24
        node = OBJECT + 0x3000 + len(nodes) * 0x100
        nodes.append(node)
        m.ret(node)
    def copy():
        at, source, _, _ = m.args()
        m.u.mem_write(at, bytes(m.u.mem_read(source, 12)))
        m.ret(at)
    def alias_enqueue():
        m.u.reg_write(m.pc, ENQUEUE)
    m.calls.update({0x15148: allocate, 0x15364: copy,
                    0x14ee4: lambda: m.ret(), 0x1585c: lambda: m.ret(),
                    0x152c8: lambda: m.ret(), 0x15880: alias_enqueue})
    for event in events:
        m.put(shared + 4, event)
        m.run(ENQUEUE_WITH_PRIORITY, ao, shared, 0)
    # Native default enqueue appended each allocated node behind the previous
    # tail. Walk the actual ARM-mutated links, not a mock deque.
    found = []
    node = m.get(ao + 0xdc)
    while node != end:
        found.append(m.get(node + 16))
        node = m.get(node + 4)
        assert len(found) <= len(events)
    assert found == events and m.get(ao + 0xec) == nodes[-1]
    node_vtable = m.get(nodes[0])
    def delete_node():
        deleted.append(m.args()[0])
        m.ret()
    m.calls[m.get(node_vtable + 4)] = delete_node
    m.calls[AFTER_DEQUEUE] = lambda: m.u.reg_write(m.pc, STOP)
    consumed = []
    for expected in events:
        m.u.reg_write(UC_ARM_REG_R4, ao)
        m.u.reg_write(UC_ARM_REG_R6, STACK + 0x1c)
        m.u.reg_write(UC_ARM_REG_R8, end)
        m.run(DEQUEUE)
        consumed.append(m.get(STACK + 0x20))
        assert consumed[-1] == expected
    assert deleted == nodes
    assert m.get(ao + 0xdc) == end and m.get(ao + 0xec) == begin
    return {'ordinary_enqueue_and_native_dequeue': 'FIFO',
            'event_order': ['previous_event', 'previous_wake', 'independent_fence'],
            'queue_links': 'executed saved ARM; no deque mock',
            'mocks': ['AO/list initialization', 'mutex/condition', 'allocation',
                      'SharedPtr', 'node deletion'],
            'concurrent_scheduling': False, 'broker_rpc_lifetime': False,
            'comm_sha256': COMM_HASH}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('comm', type=Path)
    print(json.dumps(verify(parser.parse_args().comm), indent=2))
