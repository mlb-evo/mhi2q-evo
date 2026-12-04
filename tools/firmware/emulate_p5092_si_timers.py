#!/usr/bin/env python3
"""Execute saved P5092 timer registration/cancel/expiry and event-copy ARM.

Synthetic objects; clock, OSAL rescheduling, allocation, queue and receiver
lookup are mocks. No live SI hook, real threading, queue ordering or HU access.
"""
import argparse
import json
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.emulate_p5092_si_manager import Machine, OBJECT, EXECUTE, GOT
from tools.firmware.inspect_p5092_comm_runtime import DynamicELF
from tools.firmware.inspect_p5092_si_context import SI_HASH
from tools.firmware.inspect_p5092_wireless_path import SavedELF

REGISTER = 0x1720f0
CANCEL_APP = 0x17182c
SCAN = 0x155c24
RESCHEDULE_OSAL = 0x155424
CLOCK = 0x115820
ALLOC_EVENT = 0x12ece4
ENQUEUE = 0x13f990
EVENT_EXECUTE = 0x12ff58
LOOKUP_RECEIVER = 0x12d39c
OSAL_CALLBACK = 0x155858
ALLOC_TICK_JOB = 0x11f440
ENQUEUE_TICK_JOB = 0x13f4e4
TICK_JOB_EXECUTE = 0x11f298
LOOKUP_TIMER_LISTENER = 0x11f00c
GET_TIMER_MANAGER = 0x1560a8
TIMER_CONSTRUCT = 0x1553c0
SI_AO_ID = 1
APP_CARPLAY = 0
TIMER_STARTUP = 2
TIMER_STOP = 3
TIMER_DUMP = 4
TIMER_INACTIVE = 0xffffffff
TIMER_INTERVAL = 4
TIMER_COUNTER = 8
TIMER_MANAGER = 0x10
TIMER_REGISTERED_AT = 0x18
APP_TIMER_POINTER = 8
APP_TIMER_TYPE = 0xc
EVENT_RECEIVER = 0x10
EVENT_APP = 0x1c
EVENT_TYPE = 0x20
EVENT_BYTES = 0x28
STARTUP_TIMEOUT = 0x50
STOP_TIMEOUT = 0x54
DUMP_TIMEOUT = 0x9c
NATIVE_EARLY_TICK_ALLOWANCE = 24


class TimerOracle:
    def __init__(self, si):
        self.m = m = Machine(si)
        dynamic = DynamicELF(si)
        for slot in dynamic.relocations:
            try:
                m.put(slot, dynamic.relocated_word(slot))
            except ValueError as error:
                if 'External relocation' not in str(error) and 'Unmapped address' not in str(error):
                    raise
        self.controller = OBJECT
        self.proxy = OBJECT + 0x400
        self.timer = OBJECT + 0x1400
        self.manager = OBJECT + 0x1800
        self.vector = OBJECT + 0x1c00
        self.receiver = OBJECT + 0x2000
        self.vtable = OBJECT + 0x2200
        self.app_info = OBJECT + 0x2800
        self.events = []
        self.delivered = []
        self.tick_jobs = []
        self.now = 1000
        category = OBJECT + 0x3000
        m.put(category + 0x38, 100)
        for offset in (0x88c, 0xaac):
            m.put(GOT + offset, category)
        m.put(self.controller, 0x1c12d0)
        m.put(self.controller + 4, self.proxy)
        m.put(self.controller + APP_TIMER_POINTER, self.timer)
        # A preallocated keyed app-info row and one reusable timer-manager slot.
        m.put(self.proxy + 0x4c8, 1)
        m.put(self.proxy + 0x4d0, self.vector + 0x100)
        m.put(self.vector + 0x100, self.app_info - 8)
        m.put(self.app_info - 8, APP_CARPLAY)
        m.put(self.app_info + STARTUP_TIMEOUT, 100)
        m.put(self.app_info + STOP_TIMEOUT, 200)
        m.put(self.app_info + DUMP_TIMEOUT, 300)
        m.put(self.timer, self.controller)
        m.put(self.timer + TIMER_COUNTER, TIMER_INACTIVE)
        m.put(self.timer + TIMER_MANAGER, self.manager)
        m.put(self.manager + 8, self.vector)
        m.put(self.manager + 0xc, 1)
        m.put(self.receiver + 0x1c, self.vtable)
        m.put(self.vtable + 0x24, EXECUTE)
        m.put(self.controller + 0x78 + 8, 1)
        m.put(self.controller + 0x78 + EVENT_RECEIVER, self.receiver)
        m.calls[CLOCK] = self.clock
        m.calls[RESCHEDULE_OSAL] = lambda: m.ret()
        m.calls[ALLOC_EVENT] = self.allocate
        m.calls[ENQUEUE] = self.enqueue
        m.calls[LOOKUP_RECEIVER] = self.lookup
        m.calls[EXECUTE] = self.receive
        self.osal_timer = OBJECT + 0x3400
        self.job_proxy = OBJECT + 0x3500
        osal_array = dynamic.symbol('_ZN9mediabase18CMediaTimerManager16s_osalTimerArrayE')['value']
        proxy_array = dynamic.symbol('_ZN9mediabase18CMediaTimerManager15s_jobProxyArrayE')['value']
        m.put(osal_array, self.osal_timer)
        m.put(proxy_array, self.job_proxy)
        m.put(self.job_proxy + 8, 2)  # Synthetic manager AO id, separate from SI id 1.
        manager_vtable = OBJECT + 0x3600
        m.put(self.manager + 4, manager_vtable)
        m.put(manager_vtable + 8, 0x155c1c)
        m.calls[ALLOC_TICK_JOB] = self.allocate_tick
        m.calls[ENQUEUE_TICK_JOB] = self.enqueue_tick
        m.calls[LOOKUP_TIMER_LISTENER] = lambda: m.ret(self.manager)

    def clock(self):
        self.m.put(self.m.args()[0], self.now)
        self.m.put(self.m.args()[0] + 4, 0)
        self.m.ret()

    def allocate(self):
        event = OBJECT + 0x4000 + len(self.events) * EVENT_BYTES
        self.m.ret(event)

    def enqueue(self):
        event, out_of_band, _, _ = self.m.args()
        assert out_of_band == 0
        self.events.append(event)
        self.m.ret(1)

    def lookup(self):
        assert self.m.args()[:2] == (self.receiver, 0)
        self.m.ret(self.receiver)

    def receive(self):
        receiver, app, kind, _ = self.m.args()
        assert receiver == self.receiver + 0x1c
        self.delivered.append((self.m.get(app), self.m.get(kind)))
        self.m.ret()

    def register(self, kind=TIMER_STARTUP):
        self.m.run(REGISTER, self.controller, APP_CARPLAY, kind)

    def cancel(self):
        self.m.run(CANCEL_APP, self.controller, APP_CARPLAY)

    def tick(self, elapsed):
        self.now += elapsed
        self.m.run(SCAN, self.manager)

    def deliver(self, index):
        self.m.run(EVENT_EXECUTE, self.events[index])

    def allocate_tick(self):
        self.m.ret(OBJECT + 0x5000 + len(self.tick_jobs) * 0x20)

    def enqueue_tick(self):
        job, internal, _, _ = self.m.args()
        assert internal == 1
        assert self.m.get(job + 8) == 2
        self.tick_jobs.append(job)
        self.m.ret(1)

    def queue_osal_tick(self):
        self.m.run(OSAL_CALLBACK, self.osal_timer)

    def deliver_tick(self, index):
        self.m.run(TICK_JOB_EXECUTE, self.tick_jobs[index])


def verify(path):
    si = SavedELF(path, SI_HASH)
    # Independently pinned call sites and vtable slots: do not derive expectations
    # from the implementation under test.
    for site, target in ((0x172178, 0x155314), (0x172280, 0x155390),
                         (0x17185c, 0x155314), (0x155d08, 0x15533c),
                         (0x1719d0, 0x12da08)):
        assert si.arm_bl_target(site) == target, hex(site)
    assert si.word(0x1c12d0) == 0x1718cc
    assert si.word(0x1bf8a8) == EVENT_EXECUTE
    results = []

    o = TimerOracle(si)
    o.register()
    assert o.m.get(o.vector) == o.timer
    assert o.m.get(o.manager + 0x10) == 1
    assert o.m.get(o.timer + TIMER_INTERVAL) == 100
    o.cancel()
    assert o.m.get(o.vector) == 0
    assert o.m.get(o.manager + 0x10) == 0
    assert o.m.get(o.timer + TIMER_COUNTER) == TIMER_INACTIVE
    o.tick(1000)
    assert not o.events
    results.append({'case': 'cancel_before_scan', 'events': 0})

    o = TimerOracle(si)
    o.register()
    o.tick(100 - NATIVE_EARLY_TICK_ALLOWANCE - 1)
    assert not o.events
    o.tick(1)
    assert len(o.events) == 1
    assert o.m.get(o.controller + APP_TIMER_TYPE) == 0
    o.cancel()
    o.register(TIMER_STOP)
    assert o.m.get(o.controller + APP_TIMER_POINTER) == o.timer
    assert o.m.get(o.controller + APP_TIMER_TYPE) == TIMER_STOP
    o.deliver(0)
    assert o.delivered == [(0, 2)]
    o.tick(200)
    assert len(o.events) == 2
    o.deliver(1)
    assert o.delivered == [(0, 2), (0, 3)]
    results.append({'case': 'queued_expiry_survives_cancel_and_rearm',
                    'same_timer_object': True, 'delivered': o.delivered})

    o = TimerOracle(si)
    o.register()
    o.tick(100)
    o.cancel()
    o.register()  # Same app and same type: native payload cannot distinguish launches.
    o.tick(100)
    first, second = o.events
    assert bytes(o.m.u.mem_read(first, EVENT_BYTES)) == bytes(o.m.u.mem_read(second, EVENT_BYTES))
    o.deliver(0)
    o.deliver(1)
    assert o.delivered == [(0, 2), (0, 2)]
    results.append({'case': 'two_launches_identical_native_event_bytes',
                    'compared_bytes': EVENT_BYTES, 'delivered': o.delivered})

    o = TimerOracle(si)
    o.m.put(o.app_info + STARTUP_TIMEOUT, 0)
    o.register()
    assert o.m.get(o.manager + 0x10) == 0
    assert not o.events
    o.m.put(o.app_info + DUMP_TIMEOUT, 0)
    o.register(TIMER_DUMP)
    assert len(o.events) == 1
    o.deliver(0)
    assert o.delivered == [(0, 4)]
    results.append({'case': 'zero_timeout_startup_vs_dump', 'delivered': o.delivered})

    for rearm in (False, True):
        o = TimerOracle(si)
        o.register()
        o.queue_osal_tick()
        assert len(o.tick_jobs) == 1
        o.cancel()
        o.now += 1000
        if rearm:
            o.register()
        o.deliver_tick(0)
        assert not o.events  # Old generic job scans current registrations/current time.
        if rearm:
            o.now += 100
            o.queue_osal_tick()
            o.deliver_tick(1)
            assert len(o.events) == 1
        results.append({'case': 'queued_osal_tick_after_cancel', 'rearm': rearm,
                        'old_job_expiries': 0, 'total_expiries': len(o.events)})

    affinity = []
    for thread, expected_id in ((42, SI_AO_ID), (99, 2), (100, 0)):
        o = TimerOracle(si)
        m = o.m
        registry = OBJECT + 0x6000
        mutex = OBJECT + 0x6200
        registered = OBJECT + 0x6400
        other = OBJECT + 0x6600
        managers = OBJECT + 0x6800
        other_manager = OBJECT + 0x6a00
        m.put(GOT + 0x5a8, registry)
        m.put(GOT + 0xcec, mutex)
        m.put(GOT + 0xa58, managers)
        m.put(registry + SI_AO_ID * 4, registered)
        m.put(registry + 2 * 4, other)
        m.put(registered + 0x100, SI_AO_ID)
        m.put(other + 0x100, 2)
        m.put(managers + SI_AO_ID * 4, o.manager)
        m.put(managers + 2 * 4, other_manager)
        m.calls[0x115814] = lambda: m.ret(thread)
        m.calls[0x1152a4] = lambda: m.ret(42 if m.args()[0] == registered else 99)
        m.calls[0x115598] = lambda: m.ret()
        m.calls[0x115cac] = lambda: m.ret()
        expected = {SI_AO_ID: o.manager, 2: other_manager, 0: 0}[expected_id]
        assert m.run(GET_TIMER_MANAGER) == expected
        new_timer = OBJECT + 0x6c00
        assert m.run(TIMER_CONSTRUCT, new_timer, o.controller) == new_timer
        assert m.get(new_timer + TIMER_MANAGER) == expected
        affinity.append({'synthetic_thread': thread, 'manager_ao_id': expected_id})
    return {'sha256': si.sha256, 'cases': results,
            'timer_manager_affinity': affinity,
            'executed': ['registration', 'timer manager add/remove', 'due-time scan',
                         'expiry producer', 'native event payload copy', 'event dispatch',
                         'OSAL callback', 'timer job producer and execution',
                         'AO registration lookup', 'cached manager selection', 'timer constructor'],
            'mocked': ['clock', 'OSAL rescheduling', 'event allocation',
                       'queue retention/order', 'receiver/listener lookup and controller callback'],
            'native_queue_barrier_proven': False}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('smartphone_integrator', type=Path)
    print(json.dumps(verify(parser.parse_args().smartphone_integrator), indent=2))
