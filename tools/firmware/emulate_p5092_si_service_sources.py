#!/usr/bin/env python3
"""Saved SI proxyAlive/proxyLost and shared app-state reply producer ARM.

No HU. Proxy lookup, allocation, queue retention/order and destination callback
are mocks. This does not execute COMM reply registration/unregistration.
"""
import argparse
import json
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.emulate_p5092_si_timers import TimerOracle
from tools.firmware.emulate_p5092_si_manager import OBJECT, EXECUTE, GOT
from tools.firmware.inspect_p5092_si_context import SI_HASH
from tools.firmware.inspect_p5092_wireless_path import SavedELF

PROXY_ALIVE = 0x166a30
PROXY_LOST = 0x166980
TRACKED_LOOKUP = 0x149318
SERVICE_REPLY_STATE = 0x174204
ALLOC_STATE_EVENT = 0x12ef78
STATE_EVENT_EXECUTE = 0x12f3d0
CONTROLLER_PROXY_REGISTRY = 0x30
CONTROLLER_STATE_GENERATOR = 0x860
CONTROLLER_WRAPPER = 0xcc8
WRAPPER_PROXY = 4
WRAPPER_STATE_GENERATOR = 8
EVENT_ROUTING_ID = 8
EVENT_RECEIVER = 0x10
EVENT_STATE = 0x1c
STATE_EVENT_BYTES = 0x20
REPLY_REGISTRATION_DESTRUCT = 0x167fbc
REGISTRATION_PROXY = 4
TRACKED_REFERENCE_COUNT = 0x40
ATOMIC_SUB_VALUE = 0x1152e0
PROXY_CARPLAY = 2
STATE_PROXY_STARTED = 2
NATIVE_STATE_MAP = (0, 5, 11, 3, 7, 10, 12)


class ServiceOracle(TimerOracle):
    def __init__(self, si):
        super().__init__(si)
        self.controller = OBJECT + 0x7000
        self.wrapper = self.controller + CONTROLLER_WRAPPER
        self.current_proxy = OBJECT + 0x3800
        self.states = []
        m = self.m
        category = m.get(GOT + 0x88c)
        for offset in (0xbfc, 0xc30):
            m.put(GOT + offset, category)
        for generator in (self.controller + CONTROLLER_STATE_GENERATOR,
                          self.wrapper + WRAPPER_STATE_GENERATOR):
            m.put(generator + EVENT_ROUTING_ID, 1)
            m.put(generator + EVENT_RECEIVER, self.receiver)
        m.put(self.vtable + 8, EXECUTE)
        m.calls[EXECUTE] = self.receive_state
        m.calls[ALLOC_STATE_EVENT] = self.allocate
        m.calls[TRACKED_LOOKUP] = self.proxy_lookup

    def proxy_lookup(self):
        assert self.m.args()[:2] == (self.controller + CONTROLLER_PROXY_REGISTRY, PROXY_CARPLAY)
        self.m.ret(self.current_proxy)

    def receive_state(self):
        receiver, state, _, _ = self.m.args()
        assert receiver == self.receiver + 0x1c
        self.states.append(self.m.get(state))
        self.m.ret()

    def alive(self):
        self.m.run(PROXY_ALIVE, self.controller, PROXY_CARPLAY)

    def lost(self):
        self.m.run(PROXY_LOST, self.controller, PROXY_CARPLAY)

    def reply(self, native_state):
        self.m.run(SERVICE_REPLY_STATE, self.wrapper, native_state)

    def deliver(self, index):
        self.m.run(STATE_EVENT_EXECUTE, self.events[index])


def verify(path):
    si = SavedELF(path, SI_HASH)
    assert si.arm_bl_target(0x166b50) == 0x12dc18
    assert si.arm_bl_target(0x17425c) == 0x170cb4
    assert si.arm_bl_target(0x17426c) == 0x12dc18
    assert si.word(0x1c1318) == SERVICE_REPLY_STATE
    results = []

    o = ServiceOracle(si)
    for state in range(len(NATIVE_STATE_MAP)):
        o.reply(state)
        o.deliver(state)
    assert o.states == list(NATIVE_STATE_MAP)
    o.reply(7)
    o.deliver(7)
    assert o.states[-1] == 0
    results.append({'case': 'reply_state_conversion', 'native_0_to_6': o.states[:7],
                    'out_of_range_7': o.states[7]})

    o = ServiceOracle(si)
    first_proxy = o.current_proxy
    o.alive()
    assert o.m.get(o.wrapper + WRAPPER_PROXY) == first_proxy
    o.lost()
    assert o.m.get(o.wrapper + WRAPPER_PROXY) == 0
    assert len(o.events) == 1  # App proxyLost does not emit or cancel app-state events.
    o.current_proxy += 0x100
    o.alive()
    assert o.m.get(o.wrapper + WRAPPER_PROXY) == o.current_proxy
    first, second = o.events
    assert bytes(o.m.u.mem_read(first, STATE_EVENT_BYTES)) == bytes(o.m.u.mem_read(second, STATE_EVENT_BYTES))
    o.deliver(0)
    o.deliver(1)
    assert o.states == [STATE_PROXY_STARTED, STATE_PROXY_STARTED]
    results.append({'case': 'held_proxy_alive_after_lost_and_replacement',
                    'identical_event_bytes': STATE_EVENT_BYTES, 'states': o.states})

    o = ServiceOracle(si)
    o.alive()
    o.reply(1)  # SETUP_COMPLETED report from first synthetic provider delivery.
    o.lost()
    o.reply(1)  # Directly invoke same wrapper after pointer clear.
    assert o.m.get(o.wrapper + WRAPPER_PROXY) == 0
    o.current_proxy += 0x100
    o.alive()
    o.reply(1)
    replies = [o.events[i] for i in (1, 2, 4)]
    assert all(bytes(o.m.u.mem_read(e, STATE_EVENT_BYTES)) ==
               bytes(o.m.u.mem_read(replies[0], STATE_EVENT_BYTES)) for e in replies)
    for index in (1, 2, 4):
        o.deliver(index)
    assert o.states == [5, 5, 5]
    results.append({'case': 'shared_wrapper_report_has_no_proxy_or_launch_identity',
                    'report_with_null_wrapper_proxy': True, 'states': o.states})

    for references in (2, 3):
        o = ServiceOracle(si)
        m = o.m
        registration = OBJECT + 0x3a00
        tracked = OBJECT + 0x3b00
        tracked_vtable = OBJECT + 0x3c00
        deletions = []
        m.put(registration + REGISTRATION_PROXY, tracked)
        m.put(tracked, tracked_vtable)
        m.put(tracked + TRACKED_REFERENCE_COUNT, references)
        m.put(tracked_vtable + 4, EXECUTE + 4)
        def subtract():
            address, decrement, _, _ = m.args()
            assert (address, decrement) == (tracked + TRACKED_REFERENCE_COUNT, 1)
            before = m.get(address)
            m.put(address, before - decrement)
            m.ret(before)
        def delete():
            assert m.args()[0] == tracked
            deletions.append('mock_tracked_proxy_delete')
            m.ret()
        m.calls[ATOMIC_SUB_VALUE] = subtract
        m.calls[EXECUTE + 4] = delete
        o.reply(1)
        m.run(REPLY_REGISTRATION_DESTRUCT, registration)
        assert len(deletions) == int(references == 2)
        o.deliver(0)
        assert o.states == [5]
        results.append({'case': 'registration_destructor_is_not_event_drain',
                        'prior_reference_value': references,
                        'tracked_delete_requested': bool(deletions), 'held_state': o.states[0]})
    return {'sha256': si.sha256, 'cases': results,
            'executed': ['proxyAlive/proxyLost controller bodies', 'reply callback',
                         'state converter', 'app-state event copy and dispatch',
                         'service reply registration destructor'],
            'mocked': ['tracked proxy lookup', 'allocation', 'queue retention/order',
                       'receiver lookup', 'destination controller callback',
                       'atomic decrement', 'tracked proxy deletion'],
            'comm_registration_or_shutdown_proven': False}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('smartphone_integrator', type=Path)
    print(json.dumps(verify(parser.parse_args().smartphone_integrator), indent=2))
