#!/usr/bin/env python3
"""Execute hash-pinned SI queue/removal/conversion ARM using synthetic objects.

No HU access. OS, util strings and SharedPtr calls are explicit mocks; this
verifies SI decisions and COMM dispatch, not real QNX threading or allocation.
"""
import argparse
import json
from pathlib import Path
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.inspect_p5092_si_manager import inspect
from tools.firmware.inspect_p5092_si_context import SI_HASH
from tools.firmware.inspect_p5092_comm_runtime import COMM_HASH
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.inspect_p5092_comm_runtime import DynamicELF
from tools.firmware.inspect_p5092_loader import UTIL, plt_import

GOT = 0x1c21b8
MEMORY = 0x2000000
STOP = MEMORY + 0xf000
STACK = MEMORY + 0xe000
OBJECT = MEMORY + 0x1000
EVENT = MEMORY + 0x3000
VTABLE = MEMORY + 0x4000
EXECUTE = MEMORY + 0x5000
DELETE = EXECUTE + 4
NAME = EXECUTE + 8
INTERNAL_EXECUTE = EXECUTE + 12
INTERNAL_DELETE = EXECUTE + 16
SHARED = MEMORY + 0x6000
REGISTRY = MEMORY + 0x7000
CATEGORY = MEMORY + 0x8000
MUTEX = MEMORY + 0x8100
STATE_VTABLES = {
    'Failed': 0x1c16e0, 'Failing': 0x1c1748, 'Initialized': 0x1c17b0,
    'Initializing': 0x1c1818, 'Running': 0x1c1880, 'Stopped': 0x1c18e8,
    'Stopping': 0x1c1950, 'UpdateHandling': 0x1c19b8,
    'FactorySettings': 0x1c1a20,
}


class Machine:
    def __init__(self, si, comm=None):
        from unicorn import Uc, UC_ARCH_ARM, UC_MODE_ARM, UC_HOOK_CODE
        from unicorn.arm_const import (UC_ARM_REG_R0, UC_ARM_REG_R1,
                                       UC_ARM_REG_R2, UC_ARM_REG_R3,
                                       UC_ARM_REG_SP, UC_ARM_REG_LR,
                                       UC_ARM_REG_PC, UC_ARM_REG_C1_C0_2,
                                       UC_ARM_REG_FPEXC)
        self.u = Uc(UC_ARCH_ARM, UC_MODE_ARM)
        self.regs = (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3)
        self.pc, self.lr, self.sp = UC_ARM_REG_PC, UC_ARM_REG_LR, UC_ARM_REG_SP
        # PT_LOAD ranges are below 2 MiB in the two reviewed images.
        self.u.mem_map(0, 0x200000)
        self.u.mem_map(MEMORY, 0x10000)
        for elf in (si, comm):
            if elf is not None:
                for va, offset, size in elf.segments:
                    self.u.mem_write(va, elf.raw[offset:offset + size])
        # Enable VFP for the stock payload-copy/removal instructions.
        self.u.reg_write(UC_ARM_REG_C1_C0_2, 0xf << 20)
        self.u.reg_write(UC_ARM_REG_FPEXC, 1 << 30)
        self.calls = {}
        self.u.hook_add(UC_HOOK_CODE, self.hook)

    def put(self, at, value):
        self.u.mem_write(at, struct.pack('<I', value))

    def get(self, at):
        return struct.unpack('<I', self.u.mem_read(at, 4))[0]

    def args(self):
        return tuple(self.u.reg_read(r) for r in self.regs)

    def ret(self, value=0):
        self.u.reg_write(self.regs[0], value)
        self.u.reg_write(self.pc, self.u.reg_read(self.lr))

    def hook(self, uc, address, size, opaque):
        if address in self.calls:
            self.calls[address]()
        elif address == STOP:
            uc.emu_stop()
        elif 0x115000 <= address < 0x116400:
            raise AssertionError('Unmocked external SI call %#x' % address)

    def run(self, address, *args):
        self.u.reg_write(self.sp, STACK)
        self.u.reg_write(self.lr, STOP)
        for reg, value in zip(self.regs, args):
            self.u.reg_write(reg, value)
        self.u.emu_start(address, STOP, count=10000)
        assert self.u.reg_read(self.pc) == STOP, 'Instruction limit reached'
        return self.u.reg_read(self.regs[0])


def queue_case(si, comm, registered):
    m = Machine(si, comm)
    events, pending = [], []
    for offset, target in ((0x5a8, REGISTRY), (0xcec, MUTEX),
                           (0xc60, CATEGORY), (0x9e4, 0x13edb8)):
        m.put(GOT + offset, target)
    m.put(CATEGORY + 0x38, 100)  # Disable firmware diagnostics only.
    m.put(REGISTRY + 4, OBJECT if registered else 0)
    m.put(OBJECT + 0x100, 1)
    m.put(EVENT, VTABLE)
    for offset, target in ((4, DELETE), (8, EXECUTE), (0x10, NAME)):
        m.put(VTABLE + offset, target)
    # A worker caller cannot match the registered SI thread.
    m.calls[0x115814] = lambda: m.ret(99)
    m.calls[0x1152a4] = lambda: m.ret(42)
    m.calls[0x115598] = lambda: m.ret()
    m.calls[0x115cac] = lambda: m.ret()

    def shared_ctor():
        destination, pointer, deleter, context = m.args()
        assert (pointer, deleter, context) == (EVENT, 0x13edb8, 0)
        m.put(destination, 0)
        m.put(destination + 4, pointer)
        events.append('SharedPtr.construct')
        m.ret()

    def enqueue():
        obj, shared, out_of_band, unused = m.args()
        assert (obj, m.get(shared + 4), out_of_band) == (OBJECT, EVENT, 0)
        pending.append(EVENT)
        events.append('COMM.enque')
        m.ret()

    m.calls[0x1158ec] = shared_ctor
    m.calls[0x115310] = enqueue
    m.calls[0x1155f8] = lambda: (events.append('SharedPtr.release_local'), m.ret())
    m.calls[DELETE] = lambda: (events.append('event.delete'), m.ret())
    m.calls[EXECUTE] = lambda: (events.append('event.execute'), m.ret(1))
    result = m.run(0x13f21c, 1, EVENT, 0, 0)
    assert 'event.execute' not in events  # Never execute on the producer thread.
    if registered:
        assert result == 1 and pending == [EVENT]
        # Later, the actual saved COMM dispatch reads SharedPtr+4/vtable+8.
        m.put(SHARED + 4, pending.pop())
        m.run(0x4d828, OBJECT, SHARED)
        # Invoke the real SI SharedPtr event deleter after queue release.
        m.run(0x13edb8, EVENT, 0)
        assert events == ['SharedPtr.construct', 'COMM.enque',
                          'SharedPtr.release_local', 'event.execute', 'event.delete']
    else:
        assert result == 0 and events == ['event.delete']
    return events


def creator_dispatch_case(si):
    """SI overrides COMM dispatch and drains its own internal tail queue."""
    m = Machine(si)
    creator, controller, shared = OBJECT, OBJECT + 0x200, SHARED
    internal_event, internal_vtable, tail = EVENT + 0x200, VTABLE + 0x100, REGISTRY
    m.put(creator + 0xfc, controller)
    m.u.mem_write(controller + 0x28, b'\x01')
    m.put(shared + 4, EVENT)
    m.put(EVENT, VTABLE)
    m.put(VTABLE + 8, EXECUTE)
    m.put(creator + 0x110, 1)
    m.put(creator + 0x114, tail)
    m.put(tail, internal_event)
    m.put(internal_event, internal_vtable)
    m.put(internal_vtable + 8, INTERNAL_EXECUTE)
    m.put(internal_vtable + 4, INTERNAL_DELETE)
    calls = []

    def execute():
        assert m.args()[0] == EVENT and m.get(creator + 0x108) == 1
        calls.append('queued_event.execute')
        m.ret(17)

    def internal_execute():
        assert m.args()[0] == internal_event and m.get(creator + 0x108) == 1
        calls.append('internal_tail.execute')
        m.ret(5)

    def internal_delete():
        assert m.args()[0] == internal_event
        calls.append('internal_tail.delete')
        m.ret()

    m.calls[EXECUTE] = execute
    m.calls[INTERNAL_EXECUTE] = internal_execute
    m.calls[INTERNAL_DELETE] = internal_delete
    assert m.run(0x13e7a0, creator, shared) == 17
    assert calls == ['queued_event.execute', 'internal_tail.execute', 'internal_tail.delete']
    assert not m.get(creator + 0x108) and not m.get(creator + 0x110)
    assert bytes(m.u.mem_read(controller + 0x28, 1)) == b'\0'
    return {'dispatch': '0x13e7a0', 'calls': calls,
            'tail_executes_after_queued_event': True,
            'main_event_delete_owned_by_shared_ptr_caller': True}


def removal_case(si, index):
    m = Machine(si)
    proxy, pointers = OBJECT, REGISTRY
    entries = [EVENT + n * 0xd0 for n in range(3)]
    for n, entry in enumerate(entries):
        m.put(pointers + n * 4, entry)
        m.put(entry, 100 + n)
        m.u.mem_write(entry + 8, bytes([n + 1]) * 0xc8)
    m.put(proxy + 0x1b8, len(entries))
    m.put(proxy + 0x1c0, pointers)
    m.put(proxy + 0xe8, 0xffffffff)
    m.u.mem_write(proxy + 0xf0, bytes([0x55]) * 0xc8)
    copies = []

    def payload_copy():
        destination, source, unused, unused2 = m.args()
        assert source == proxy + 0xf0
        copies.append(destination)
        m.u.mem_write(destination, bytes(m.u.mem_read(source, 0xc8)))
        m.ret(destination)

    m.calls[0x1698c0] = payload_copy
    m.run(0x169974, proxy, 100 + index)
    found = 0 <= index < 3
    assert m.get(proxy + 0x1b8) == 3 - int(found)
    if found:
        expected = [p for n, p in enumerate(entries) if n != index] + [entries[index]]
        assert [m.get(pointers + n * 4) for n in range(3)] == expected
        assert m.get(entries[index]) == 0xffffffff
        assert copies == [entries[index] + 8]
        assert bytes(m.u.mem_read(entries[index] + 8, 0xc8)) == bytes([0x55]) * 0xc8
    else:
        assert not copies


def insertion_case(si, existing):
    """Real add/copy code with preallocated rows; string assignment mocked."""
    m = Machine(si)
    proxy, pointers, source = OBJECT, REGISTRY, SHARED
    rows = [EVENT, EVENT + 0x200]
    m.put(GOT + 0x6e4, CATEGORY)
    m.put(CATEGORY + 0x38, 100)
    m.put(proxy + 0x1b8, 1)
    m.put(proxy + 0x1bc, 2)
    m.put(proxy + 0x1c0, pointers)
    for index, row in enumerate(rows):
        m.put(pointers + index * 4, row)
        m.put(row, 100 + index)
        m.u.mem_write(row + 8, bytes([0x55]) * 0xc8)
    m.u.mem_write(source, bytes(range(0xc8)))
    copied = []

    def assign_string():
        destination, origin, unused, unused2 = m.args()
        copied.append((destination, origin))
        m.u.mem_write(destination, bytes(m.u.mem_read(origin, 0x28)))
        m.ret(destination)

    m.calls[0x11573c] = assign_string
    m.run(0x16ec80, proxy, 100 if existing else 102, source)
    if existing:
        assert m.get(proxy + 0x1b8) == 1 and not copied
        assert bytes(m.u.mem_read(rows[0] + 8, 0xc8)) == bytes([0x55]) * 0xc8
    else:
        assert m.get(proxy + 0x1b8) == 2 and m.get(rows[1]) == 102
        assert copied == [(rows[1] + 8 + n, source + n)
                          for n in (0x1c, 0x44, 0x6c, 0x94)]
        # Final three padding bytes are not part of the stock payload copy.
        assert bytes(m.u.mem_read(rows[1] + 8, 0xc5)) == bytes(range(0xc5))
    return {'existing_numeric_id': existing, 'string_assignments': len(copied),
            'row_count': m.get(proxy + 0x1b8)}


def canonical_persisted_case(si, name_flags):
    """Actual persisted lookup/name/flag path; prepared hash and collision mocked.

    Does not install a detour: the two proposed call boundaries supply an
    already-prepared digest and report reuse. All lookup/comparison/flag/name
    decisions inside addUniqueID execute the reviewed ARM body unchanged.
    """
    m = Machine(si)
    proxy, payload, record, pointers = OBJECT, EVENT, SHARED, REGISTRY
    native = DynamicELF(si)
    canonical = b'7bbd5e395f6b8f44bfa4b7178061fd53'
    saved_name = b'Saved Phone'
    allocation = MEMORY + 0xa000
    calls = []

    def string(at, raw):
        nonlocal allocation
        m.u.mem_write(at, bytes(0x28))
        m.u.mem_write(at + 6, b'\x01')  # ref-backed, avoids inline capacity
        m.put(at + 8, len(raw))
        ref, data = allocation, allocation + 4
        allocation += 0x100
        m.put(at + 0xc, ref)
        m.put(ref, data)
        m.u.mem_write(data, raw + b'\0')

    m.put(GOT + 0x6e4, CATEGORY)
    m.put(CATEGORY + 0x38, 100)
    for offset, expected in ((0xdc8, 0x20), (0xa4c, 0x40)):
        address = native.relocated_word(GOT + offset)
        assert si.word(address) == expected
        m.put(GOT + offset, address)
    m.put(proxy + 8, 500)
    m.put(proxy + 0x220, 1)
    m.put(proxy + 0x224, 1)
    m.put(proxy + 0x228, pointers)
    m.put(pointers, record)
    m.put(record, 100)
    m.put(record + 0x2c, name_flags | 0x10)  # preserve DEACTIVATED consent
    string(record + 4, canonical)
    string(record + 0x30, saved_name)
    string(payload + 0x6c, canonical)
    string(payload + 0x1c, b'New Advertised Name')
    string(payload + 0x44, b'A-bC012')
    m.u.mem_write(payload + 8, struct.pack('<HH', 0x05ac, 0x1234))
    persisted_before = bytes(m.u.mem_read(record, 0x58))

    def hash_boundary():
        assert m.args() == (proxy, 0x05ac, 0x1234, payload + 0x44)
        assert m.get(m.u.reg_read(m.sp)) == payload + 0x6c
        calls.append('prepared_serial_digest')
        m.ret()

    def collision_boundary():
        assert m.args()[:2] == (proxy, 100)
        calls.append('same_phone_attached_reuse')
        m.ret(0)

    def compare():
        left, right, size, unused = m.args()
        assert size == len(canonical)
        assert bytes(m.u.mem_read(left, size)) == canonical
        assert bytes(m.u.mem_read(right, size)) == canonical
        calls.append('exact_persisted_address_compare')
        m.ret(0)

    def assign():
        destination, origin, unused, unused2 = m.args()
        assert (destination, origin) == (payload + 0x1c, record + 0x30)
        m.u.mem_write(destination, bytes(m.u.mem_read(origin, 0x28)))
        calls.append('restore_saved_name')
        m.ret(destination)

    def log_construct():
        m.put(m.args()[0] + 4, CATEGORY)
        m.ret()

    m.calls[0x156800] = log_construct
    m.calls[0x156b4c] = lambda: m.ret()
    m.calls[0x156b88] = lambda: m.ret()
    m.calls[0x16cefc] = hash_boundary
    m.calls[0x168f18] = collision_boundary
    m.calls[0x115598] = lambda: m.ret()
    m.calls[0x115cac] = lambda: m.ret()
    m.calls[0x115b8c] = compare
    m.calls[0x11573c] = assign
    assert m.run(0x16eee4, proxy, payload) == 100
    assert m.get(proxy + 8) == 500
    assert bytes(m.u.mem_read(record, 0x58)) == persisted_before
    assert calls[:3] == ['prepared_serial_digest', 'exact_persisted_address_compare',
                         'same_phone_attached_reuse']
    assert ('restore_saved_name' in calls) == bool(name_flags)
    return {'saved_name_flags': name_flags, 'deactivated_flag_preserved': True,
            'numeric_id': 100, 'counter_unchanged': True, 'calls': calls,
            'scope': 'Real persisted ARM path; two interception boundaries mocked'}


def init_active_app_case(si, stack_index):
    """Actual CarPlay context initialization, including its invalid USB index.

    String allocation/conversion and app-specific descriptor storage are mocks;
    row lookup, parameter extraction and USB route decisions execute native ARM.
    The guard records the USB-table read rather than pretending -1 is supported.
    """
    from unicorn import UC_HOOK_MEM_READ
    m = Machine(si)
    proxy, state, row, pointers = OBJECT, EVENT, SHARED, REGISTRY
    app_row, app_pointers = MEMORY + 0x9000, REGISTRY + 0x100
    m.put(state + 0x60, proxy)
    m.put(GOT + 0x6e4, CATEGORY)
    m.put(CATEGORY + 0x38, 100)
    m.put(proxy + 0x1b8, 1)
    m.put(proxy + 0x1c0, pointers)
    m.put(pointers, row)
    m.put(row, 100)
    payload = row + 8
    m.u.mem_write(payload + 8, struct.pack('<HH', 0x05ac, 0x1234))
    m.u.mem_write(payload + 0xc, bytes((3, 4, 0, 1)))
    m.put(payload + 0x14, 2)  # WLAN; stock initializer still uses USB fields.
    m.put(payload + 0x18, 2)
    m.put(payload + 0xbc, stack_index & 0xffffffff)
    m.put(proxy + 0x4c8, 1)
    m.put(proxy + 0x4d0, app_pointers)
    m.put(app_pointers, app_row)
    m.put(app_row, 0)  # CarPlay app ID.
    app_info = app_row + 8
    m.put(app_info + 0x60, 7)
    m.put(app_info + 0x64, 9)
    m.u.mem_write(app_info + 0x69, b'\x01')
    m.put(app_info + 0x94, 11)
    # A nonzero sentinel exposes any table indexing; no synthetic USB exists.
    table_address = proxy + 0x26a + stack_index * 0x44
    m.u.mem_write(table_address, b'\x81')
    reads, assignments, descriptors = [], [], []

    def read_guard(uc, access, address, size, value, opaque):
        if address == table_address:
            reads.append(address - proxy)

    m.u.hook_add(UC_HOOK_MEM_READ, read_guard)

    def assign():
        destination, origin, unused, unused2 = m.args()
        assignments.append((destination - proxy, origin - payload))
        m.ret(destination)

    def utf8():
        destination, origin, unused, unused2 = m.args()
        assert origin == payload + 0x44
        m.u.mem_write(destination, bytes(0x28))
        m.u.mem_write(destination + 0xc, b'ExactSerial\0')
        m.ret(destination)

    def store_descriptor():
        destination, app_id, descriptor, unused = m.args()
        assert destination == state + 0x98 and m.get(app_id) == 0
        descriptors.append('carplay_app_descriptor')
        m.ret()

    m.calls[0x11573c] = assign
    m.calls[0x1566d8] = lambda: m.ret()  # bounded native string conversion
    m.calls[0x128124] = lambda: m.ret()  # descriptor constructor
    m.calls[0x115e68] = utf8
    m.calls[0x115598] = lambda: m.ret()  # pthread mutex lock
    m.calls[0x115cac] = lambda: m.ret()  # native Mutex::unlock forwards here
    m.calls[0x19baac] = lambda: m.ret()  # descriptor text formatter
    m.calls[0x1153b8] = lambda: m.ret()  # UnicodeString destructor
    m.calls[0x13a800] = lambda: m.ret()  # temporary UTF-8 destructor
    m.calls[0x128238] = store_descriptor
    m.calls[0x128080] = lambda: m.ret()  # descriptor destructor
    m.run(0x185bd4, state, 0, 100)
    assert m.get(proxy + 0x4d8) == 0 and m.get(proxy + 0x4e8) == 100
    assert m.get(proxy + 0x4ec) == 7 and m.get(proxy + 0x4f0) == 9
    assert m.get(proxy + 0x4f4) == (stack_index & 0xffffffff)
    assert m.get(proxy + 0x568) == 100
    assert m.get(proxy + 0x56c) == m.get(proxy + 0x570) == 11
    assert bytes(m.u.mem_read(proxy + 0x530, 3)) == bytes((4, 1, 3))
    assert bytes(m.u.mem_read(proxy + 0x534, 2)) == b'\xac\x05'
    assert reads == [table_address - proxy] * 2
    assert descriptors == ['carplay_app_descriptor']
    return {'usb_stack_index': stack_index, 'connection_type': 'WLAN',
            'usb_table_reads_relative_to_proxy': reads,
            'setup_retries': 7, 'runtime_retries': 9,
            'down_time_retries': 11, 'active_numeric_id': 100,
            'calls': descriptors, 'safe_wireless_initializer': False}


def mmi_case(si, state):
    """Real Running switch/writes; lifecycle bodies are recorded boundaries."""
    m = Machine(si)
    proxy, running, controller = OBJECT, EVENT, MEMORY + 0xa100
    singleton = MEMORY + 0xa000
    m.put(running + 0x60, proxy)
    m.put(proxy + 0x4e8, 100)
    m.put(proxy + 0x4d8, 0)
    m.put(proxy + 0x4dc, state)
    m.put(GOT + 0x8b4, CATEGORY)
    m.put(CATEGORY + 0x38, 100)
    m.put(GOT + 0xe34, singleton)
    m.put(singleton, controller)
    calls = []
    boundaries = {
        0x168d3c: 'update_saved_flags',
        0x174738: 'stock_service_deinitialize',
        0x17182c: 'cancel_app_timer',
        0x1720f0: 'start_app_timer',
        0x184020: 'state_cleanup',
        0x17fc38: 'stock_app_lifecycle',
        0x184838: 'stock_process_stop',
    }
    for address, name in boundaries.items():
        def boundary(name=name):
            calls.append(name)
            m.ret()
        m.calls[address] = boundary
    m.run(0x187dc0, running, 100, 0)
    assert bytes(m.u.mem_read(proxy + 0x560, 1)) == b'\x01'
    if state == 5:
        assert calls == ['update_saved_flags', 'stock_service_deinitialize',
                         'cancel_app_timer', 'start_app_timer']
        assert m.get(proxy + 0x4dc) == 6
    elif state == 9:
        assert calls == ['update_saved_flags', 'state_cleanup', 'stock_app_lifecycle']
    elif state == 11:
        assert calls == ['update_saved_flags', 'stock_process_stop']
    return {'internal_state': state, 'calls': calls,
            'after_state': m.get(proxy + 0x4dc)}


def running_watchdog_cookie_case(si, reported):
    """High watchdog states target active app even with a mismatched cookie."""
    m = Machine(si)
    state, proxy, controller, report = OBJECT, EVENT, SHARED, REGISTRY
    m.put(state + 0x60, proxy)
    m.put(proxy + 0x4d8, 0)
    m.put(proxy + 0x4dc, 5)
    m.put(proxy + 0x4e8, 100)
    m.put(proxy + 0x4e0, 3)
    m.put(proxy + 0x4e4, 7)
    m.put(report, reported)
    m.put(GOT + 0x8b4, CATEGORY)
    m.put(CATEGORY + 0x38, 100)
    m.put(GOT + 0xe34, 0x1c5910)
    m.put(0x1c5910, controller)
    calls = []

    def cancel():
        assert m.args()[:2] == (controller + 0xe78, 0)
        calls.append('cancel_active_app_timer')
        m.ret()

    def enqueue():
        target, app, flag, unused = m.args()
        assert target == state + 0x68 and m.get(app) == 0 and m.get(flag) == 1
        calls.append('enqueue_active_app_job')
        m.ret()

    m.calls[0x17182c] = cancel
    m.calls[0x12da08] = enqueue
    m.run(0x187b78, state, 14, report)
    if reported in (2, 4):
        assert m.get(proxy + 0x4e0) == reported
        assert calls == ['cancel_active_app_timer', 'enqueue_active_app_job']
    else:
        assert m.get(proxy + 0x4e0) == 3 and not calls
    return {'active_cookie': 7, 'reported_cookie': 14, 'reported_state': reported,
            'new_watchdog_state': m.get(proxy + 0x4e0), 'calls': calls,
            'payload_has_session_generation': False}


def running_service_publication_case(si):
    """Real Running service-start report publishes active but keeps core state 5."""
    m = Machine(si)
    state, proxy, controller, report = OBJECT, EVENT, SHARED, REGISTRY
    m.put(state + 0x60, proxy)
    m.put(proxy + 0x4d8, 0)
    m.put(proxy + 0x4dc, 5)
    m.put(proxy + 0x4e8, 100)
    m.put(proxy + 0x4ec, 0)
    m.put(proxy + 0x4f0, 0)
    m.put(proxy + 0x420 + 0x60, 0)
    m.put(proxy + 0x420 + 0x64, 0)
    m.put(proxy + 0x4c8, 0)
    m.put(GOT + 0xe34, 0x1c5910)
    m.put(0x1c5910, controller)
    m.put(controller + 0xcc4, NAME)
    m.put(GOT + 0x8b4, CATEGORY)
    m.put(CATEGORY + 0x38, 100)
    publications = []

    def publish():
        assert m.args() == (NAME, 100, 0, 3)
        publications.append({'internal_report': 3, 'teardown_indication': m.get(m.u.reg_read(m.sp)),
                             'report': m.get(m.u.reg_read(m.sp) + 4)})
        m.ret()

    m.calls[0x1831e0] = publish
    m.put(report, 3)
    assert m.run(0x183f20, state) == 1
    m.run(0x186af0, state, report)
    assert m.get(proxy + 0x4dc) == 5  # Core remains INITIALIZED.
    assert bytes(m.u.mem_read(proxy + 0x563, 1)) == b'\x01'
    assert publications == [{'internal_report': 3, 'teardown_indication': 0, 'report': 1}]
    m.put(proxy + 0x4d8, 0xffffffff)
    assert m.run(0x183f20, state) == 0
    converter = Machine(si)
    converter.put(GOT + 0x8b4, CATEGORY)
    states = {reported: converter.run(0x170d0c, 0, reported, 0) for reported in (3, 5, 10)}
    assert states == {3: 2, 5: 1, 10: 3}
    names = {}
    for value in (0, 1, 2, 3):
        address = converter.run(0x1804b8, value)
        names[value] = bytes(converter.u.mem_read(address, 32)).split(b'\0')[0].decode('ascii')
    assert names == {0: 'DISCONNECTED', 1: 'CONNECTED', 2: 'STARTED', 3: 'STOPPED'}
    return {'native_core_state': 5, 'native_service_started_flag': 1,
            'publication_internal_to_dsi': states, 'dsi_names': names,
            'busy_is_app_not_state': True,
            'native_running_handler_and_base_publication': 'EXECUTED'}


def stock_wlan_connect_case(si):
    """Real Running connect accepts a listed WLAN row with permitted gates.

    Coding/FEC/method/flags/busy/UUID queries are explicit successful mocks.
    The existing attached lookup and Running connect branch execute. Intercept
    initActiveApp/service enqueue to expose the hazard without USB preparation.
    """
    m = Machine(si)
    state, controller, proxy = OBJECT, SHARED, EVENT
    row, pointers = REGISTRY, REGISTRY + 0x200
    calls = []
    m.put(state + 0x60, proxy)
    m.put(GOT + 0x8b4, CATEGORY)
    m.put(CATEGORY + 0x38, 100)
    m.put(GOT + 0xe34, 0x1c5910)
    m.put(0x1c5910, controller)
    m.put(controller + 0xcc4, NAME)
    m.put(GOT + 0x8d4, REGISTRY + 0x400)
    m.put(REGISTRY + 0x400, 0)
    m.put(proxy + 0x1b8, 1)
    m.put(proxy + 0x1bc, 1)
    m.put(proxy + 0x1c0, pointers)
    m.put(pointers, row)
    m.put(row, 100)
    m.put(row + 8 + 0x14, 2)  # WLAN
    m.put(row + 8 + 0x18, 2)  # CarPlay
    for query in (0x16924c, 0x169488, 0x168f7c, 0x169508):
        m.calls[query] = lambda: m.ret(1)
    m.calls[0x17d1e4] = lambda: m.ret(0)  # no pending USB reset
    m.calls[0x183f20] = lambda: m.ret(0)  # idle app context
    m.calls[0x168dec] = lambda: m.ret()   # record UUID

    def init():
        assert m.args()[:3] == (state, 0, 100)
        calls.append('initActiveApp(WLAN)')
        m.ret()

    def enqueue():
        assert m.args()[:2] == (controller + 0x10a8, 0)
        calls.append('stock_activation_queue')
        m.ret()

    m.calls[0x185bd4] = init
    m.calls[0x1800a0] = enqueue
    m.run(0x188060, state, 100, 0)
    assert calls == ['initActiveApp(WLAN)', 'stock_activation_queue']
    return {'native_handler': '0x188060', 'connection_type': 'WLAN',
            'permitted_query_boundaries': 'MOCKED', 'calls': calls,
            'must_consume_wireless_before_stock_connect': True}


def running_stock_callback_case(si, kind, app_id=0):
    """An old native callback can match a newly published wireless CarPlay app.

    Firmware timer/job payloads have app ID/state but no wireless generation.
    Record their lifecycle/event boundaries with a synthetic INITIALIZED owner.
    """
    m = Machine(si)
    proxy, state, singleton, controller = OBJECT, EVENT, REGISTRY, SHARED
    app, timer = MEMORY + 0x9000, MEMORY + 0x9100
    m.put(state + 0x60, proxy)
    m.put(proxy + 0x4d8, 0)
    m.put(proxy + 0x4dc, 5)
    m.put(GOT + 0x8b4, CATEGORY)
    m.put(CATEGORY + 0x38, 100)
    m.put(GOT + 0xe34, singleton)
    m.put(singleton, controller)
    m.put(app, app_id)
    m.put(timer, 1)
    calls = []

    def runtime_failure():
        obj, reported_state, unused, unused2 = m.args()
        assert obj == state + 0x68 and m.get(reported_state) == 13
        calls.append('enqueue_native_app_state_13')
        m.ret()

    def service_job():
        assert m.args()[0] == controller + 0xcc8
        calls.append('stock_service_job')
        m.ret()

    m.calls[0x12dc18] = runtime_failure
    m.calls[0x174654] = service_job
    if kind == 'timer':
        m.run(0x1878e8, state, app, timer)
        assert calls == ([] if app_id else ['enqueue_native_app_state_13'])
    elif kind == 'job':
        m.run(0x187d04, state)
        assert calls == ['stock_service_job']
    else:
        raise ValueError(kind)
    return {'kind': kind, 'app_id': app_id, 'internal_state': 5, 'calls': calls,
            'wireless_generation_in_stock_payload': False}


def abstract_disconnect_case(si, exists, saved_flag, removal):
    """Other controller states use Abstract; test its actual filtering/writes."""
    m = Machine(si)
    proxy, state, pointers, row = OBJECT, EVENT, REGISTRY, SHARED
    singleton, controller = MEMORY + 0xa000, MEMORY + 0xa100
    m.put(state + 0xb0, CATEGORY)
    m.put(CATEGORY + 0x38, 100)
    m.put(state + 0x60, proxy)
    m.put(proxy + 0x1b8, int(exists))
    m.put(proxy + 0x1c0, pointers)
    m.put(pointers, row)
    m.put(row, 100)
    m.put(GOT + 0x8d4, MEMORY + 0x8200)
    native = DynamicELF(si)
    flag_address = native.relocated_word(GOT + 0x8d4)
    assert si.word(flag_address) == 0x10
    m.put(MEMORY + 0x8200, si.word(flag_address))
    m.put(GOT + 0xe34, singleton)
    m.put(singleton, controller)
    calls = []

    def check_flag():
        assert m.args()[:3] == (proxy, 100, 0x10)
        calls.append('check_saved_flags')
        m.ret(saved_flag)

    def update_flag():
        assert m.args()[:3] == (proxy, 100, 0x10)
        calls.append('update_saved_flags')
        m.ret()

    def deactivate_device():
        assert m.args()[:3] == (controller + 0x10a8, 100, row + 8)
        calls.append('media_connector_deactivate_boundary')
        m.ret()

    m.calls[0x168ca4] = check_flag
    m.calls[0x168d3c] = update_flag
    m.calls[0x17f088] = deactivate_device
    m.run(0x185234, state, 100, removal)
    expected = [] if not exists else ['check_saved_flags']
    if exists and not saved_flag and not removal:
        expected += ['update_saved_flags', 'media_connector_deactivate_boundary']
    assert calls == expected
    return {'row_exists': exists, 'saved_flag': saved_flag,
            'removal_argument': removal, 'calls': calls}


def controller_state_case(si):
    """Real existing-state enter/exit; capture its DSI integration-state call."""
    m = Machine(si)
    controller, initialized, running = OBJECT, EVENT, EVENT + 0x200
    singleton, dsi, vtable = REGISTRY, SHARED, VTABLE
    m.put(GOT + 0x8b4, CATEGORY)
    m.put(CATEGORY + 0x38, 100)
    m.put(GOT + 0xe34, singleton)
    m.put(singleton, controller)
    m.put(controller + 0x734, dsi)
    m.put(dsi, vtable)
    m.put(vtable + 0x24, EXECUTE)
    m.put(controller + 0x11d0, 1)
    for index, address, table in ((1, initialized, 0x1c17b0), (2, running, 0x1c1880)):
        m.put(controller + 0x11d8 + index * 4, address)
        m.put(address, table + 8)
        m.put(address + 0x20, index)
    published = []

    def publication():
        owner, value, unused, unused2 = m.args()
        assert owner == dsi
        published.append(value)
        m.ret()

    m.calls[EXECUTE] = publication
    m.run(0x165668, controller, 2)
    assert m.get(controller + 0x11d0) == 2
    assert published == [m.run(0x170ce0, 2)]
    m.run(0x165668, controller, 1)
    assert m.get(controller + 0x11d0) == 1
    assert published[-1] == m.run(0x170ce0, 1)
    return {'initialized_index': 1, 'running_index': 2,
            'published_integration_states': published,
            'scope': 'Preexisting Initialized/Running objects only; DSI call mocked'}


def carplay_coding_case(si):
    """Actual read-only CarPlay coding and VID/PID blacklist queries."""
    m = Machine(si)
    proxy, entries = OBJECT, REGISTRY
    m.put(GOT + 0x540, CATEGORY)
    m.put(CATEGORY + 0x38, 100)
    results = []
    for mode in range(4):
        m.put(proxy + 0x410, mode)
        for enabled in (0, 1):
            m.u.mem_write(proxy + 0x3f1, bytes([enabled]))
            allowed = m.run(0x1693b0, proxy, 2, 1)
            assert allowed == int(mode == 3 and enabled == 1)
            results.append(allowed)
    m.put(proxy + 0x33c + 4, 0)
    m.put(proxy + 0x33c + 8, entries)
    assert m.run(0x16a348, proxy, 2, 0x5ac, 0x12a8) == 0
    m.put(proxy + 0x33c + 4, 1)
    m.put(entries, 0x5ac)
    m.put(entries + 4, 0x12a8)
    assert m.run(0x16a348, proxy, 2, 0x5ac, 0x12a8) == 1
    assert m.run(0x16a348, proxy, 2, 0x5ac, 0x12a9) == 0
    return {'carplay_mode_feature_results': results,
            'blacklist_exact_vid_pid_checked': True}


def serial_utf8_case(util, serial, inline=False):
    """Actual utf8/ensure-capacity/copy-constructor, preallocated native storage.

    Native UnicodeString8::utf8 copies the byte representation; the resulting
    +8 length is its exact byte count. Only mutex and atomic primitives are mocks.
    This says nothing about another physical phone's supplied iAP2 serial.
    """
    m = Machine(util)
    dynamic = DynamicELF(util)
    for address in dynamic.relocations:
        try:
            m.put(address, dynamic.relocated_word(address))
        except ValueError as error:
            if 'External relocation' not in str(error):
                raise
    source, destination, ref, raw = OBJECT, EVENT, SHARED, REGISTRY
    m.put(source + 8, len(serial))
    if inline:
        assert len(serial) + 1 <= 16
        raw = source + 0xc
    else:
        m.u.mem_write(source + 6, b'\x01')
        m.put(source + 0xc, ref)
        m.put(source + 0x10, len(serial) + 1)
        m.put(ref, raw)
        m.put(ref + 4, 1)
    m.u.mem_write(raw, serial + b'\xa5')
    primitives = []

    def atomic_add():
        address, value, unused, unused2 = m.args()
        assert (address, value) == (ref + 4, 1)
        old = m.get(address)
        m.put(address, old + value)
        primitives.append('increment_ref_count')
        m.ret(old)

    def memcpy():
        target, origin, size, unused = m.args()
        assert inline and size == 16
        m.u.mem_write(target, bytes(m.u.mem_read(origin, size)))
        primitives.append('copy_inline_bytes')
        m.ret(target)

    m.calls[0x290ec] = lambda: m.ret()  # pthread mutex lock
    m.calls[0x28b10] = lambda: m.ret()  # native mutex unlock primitive
    m.calls[0x2a0e8] = lambda: m.ret()  # native mutex initialization primitive
    m.calls[0x2929c] = atomic_add
    m.calls[0x28ab0] = memcpy
    function = dynamic.symbol('_ZNK4util14UnicodeString84utf8Ev')['value']
    assert m.run(function, destination, source) == destination
    assert m.get(destination + 8) == len(serial)
    if inline:
        output = destination + 0xc
        assert primitives == ['copy_inline_bytes']
    else:
        assert m.get(destination + 0xc) == ref and m.get(ref + 4) == 2
        output = m.get(ref)
        assert primitives == ['increment_ref_count']
    assert bytes(m.u.mem_read(output, len(serial) + 1)) == serial + b'\0'
    return {'serial_byte_count': len(serial), 'inline_storage': inline,
            'exact_bytes_preserved': True, 'calls': primitives}


def serial_digest_case(util, serial):
    """Real saved MD5 rounds/padding; only vector/OS allocation are mocked."""
    import hashlib
    dynamic = DynamicELF(util)
    m = Machine(util)
    for address in dynamic.relocations:
        try:
            m.put(address, dynamic.relocated_word(address))
        except ValueError as error:
            if 'External relocation' not in str(error):
                raise
    heap, raw = MEMORY + 0xa000, MEMORY + 0xb000
    m.u.mem_write(raw, serial)
    m.u.mem_write(OBJECT + 104, bytes([0xa5]) * 16)

    def redirect(value):
        m.u.reg_write(m.pc, value)

    def vector_resize():
        obj, grow, length, source = m.args()
        assert (obj, grow, length) == (OBJECT + 0x5c, 1, 16)
        m.put(obj, length)
        m.put(obj + 4, heap)
        m.put(obj + 8, length)
        m.ret()

    def make_room():
        obj, index, length, unused = m.args()
        assert (obj, index, length) == (OBJECT + 0x5c, 0, 16)
        m.put(obj, length)
        m.put(obj + 4, heap)
        m.put(obj + 8, length)
        m.ret()

    def copy():
        dest, source, size, unused = m.args()
        m.u.mem_write(dest, bytes(m.u.mem_read(source, size)))
        m.ret(dest)

    def fill():
        dest, value, size, unused = m.args()
        m.u.mem_write(dest, bytes([value & 255]) * size)
        m.ret(dest)

    external = {
        'free': lambda: m.ret(), 'memcpy': copy, 'memmove': copy, 'memset': fill,
        '_ZN3ipl6vectorIhNS_9allocatorIhEEE8m_resizeEbjRKh': vector_resize,
        '_ZN3ipl6vectorIhNS_9allocatorIhEEE9make_roomEjj': make_room,
    }
    for address in range(0x28000, 0x2b000, 4):
        words = [util.word(address + offset) for offset in (0, 4, 8)]
        if [w & 0xfffff000 for w in words] != [0xe28fc000, 0xe28cc000, 0xe5bcf000]:
            continue
        name = plt_import(util, address)
        if name in external:
            m.calls[address] = external[name]
        else:
            try:
                value = dynamic.symbol(name)['value']
            except ValueError:
                continue
            m.calls[address] = lambda value=value: redirect(value)
    symbols = {
        'construct': ('_ZN4util9MD5EngineC1Ev', 0xd6a6c),
        'update': ('_ZN4util9MD5Engine10updateImplEPKvj', 0xd68c8),
        'digest': ('_ZN4util9MD5Engine6digestEv', 0xd6ad8),
        'destroy': ('_ZN4util9MD5EngineD1Ev', 0xd6998),
    }
    for name, (symbol, expected) in symbols.items():
        assert dynamic.symbol(symbol)['value'] == expected
    m.run(symbols['construct'][1], OBJECT)
    m.run(symbols['update'][1], OBJECT, raw, len(serial))
    digest = m.run(symbols['digest'][1], OBJECT)
    assert m.get(digest) == 16
    result = bytes(m.u.mem_read(m.get(digest + 4), 16)).hex()
    assert result == hashlib.md5(serial).hexdigest()
    assert bytes(m.u.mem_read(OBJECT + 104, 16)) == bytes([0xa5]) * 16
    m.run(symbols['destroy'][1], OBJECT)
    return result


def verify(si_path, comm_path, util_path=None):
    evidence = inspect(si_path, comm_path)
    si, comm = SavedELF(si_path, SI_HASH), SavedELF(comm_path, COMM_HASH)
    present = queue_case(si, comm, True)
    absent = queue_case(si, comm, False)
    for index in (0, 1, 2, 8):
        removal_case(si, index)
    m = Machine(si)
    assert m.run(0x170dfc, 2) == 4
    assert m.run(0x170dfc, 4) == 8
    assert m.run(0x170e4c, 2, 0) == 1
    assert m.run(0x170e4c, 4, 0) == 0
    assert m.run(0x1346b4, 1) == 0x1a53f8
    assert m.run(0x170d0c, 0, 5, 0) == 1
    assert m.run(0x170d0c, 0, 3, 0) == 2
    assert m.run(0x170d0c, 0, 10, 0) == 3
    app_states = {}
    for state, expected in ((0, 'UNKNOWN'), (3, 'SERVICE_STARTED'),
                             (5, 'INITIALIZED'), (6, 'DEINITIALIZING'),
                             (10, 'SERVICE_STOPPED')):
        address = m.run(0x172d4c, state)
        name = bytes(m.u.mem_read(address, 100)).split(b'\0')[0].decode('ascii')
        assert name == expected
        app_states[state] = name
    result = {'sha256': evidence['sha256'], 'registered_queue': present,
            'unregistered_queue': absent, 'removal_cases': 4,
            'carplay_internal_app': 0, 'carplay_internal_method': 2,
            'carplay_dsi_method': 4, 'controller_queue_id': 1,
            'scope': 'Saved ARM decisions; OS/util allocation and threads mocked',
              'deployment_ready': False}
    result['internal_app_states'] = app_states
    result['si_creator_dispatch'] = creator_dispatch_case(si)
    result['watchdog_cookie_hazards'] = [running_watchdog_cookie_case(si, state)
                                          for state in (0, 1, 2, 4)]
    result['native_service_publication'] = running_service_publication_case(si)
    result['stock_wlan_connect_hazard'] = stock_wlan_connect_case(si)
    result['stock_wireless_initialization_hazard'] = init_active_app_case(si, -1)
    result['canonical_persisted_reuse'] = [canonical_persisted_case(si, flags)
                                           for flags in (0, 0x20, 0x40, 0x60)]
    result['insertion_cases'] = [insertion_case(si, existing) for existing in (True, False)]
    for function, expected in ((0x173138, ('UNKNOWN', 'USB', 'WLAN')),
                               (0x17319c, ('NONE', 'RUNNING', 'DONE', 'FAILED'))):
        names = []
        for state, name in enumerate(expected):
            address = m.run(function, state)
            actual = bytes(m.u.mem_read(address, 100)).split(b'\0')[0].decode('ascii')
            assert actual == name
            names.append(actual)
        result['connection_types' if function == 0x173138 else 'device_test_states'] = names
    result['mmi_disconnect_cases'] = [mmi_case(si, state) for state in (5, 9, 11)]
    result['stock_callback_hazards'] = [running_stock_callback_case(si, 'timer', app)
                                        for app in (0, 1)]
    result['stock_callback_hazards'].append(running_stock_callback_case(si, 'job'))
    handlers = {name: si.word(address + 8 + 0x20)
                for name, address in STATE_VTABLES.items()}
    assert handlers.pop('Running') == 0x187dc0
    assert set(handlers.values()) == {0x185234}
    result['other_state_disconnect_handler'] = '0x185234'
    result['controller_state_transition'] = controller_state_case(si)
    result['carplay_usb_coding_queries'] = carplay_coding_case(si)
    result['abstract_disconnect_cases'] = [
        abstract_disconnect_case(si, exists, saved_flag, removal)
        for exists, saved_flag, removal in ((False, 0, 0), (True, 1, 0),
                                            (True, 0, 1), (True, 0, 0))
    ]
    if util_path is not None:
        util = SavedELF(util_path, UTIL)
        result['sha256']['util'] = util.sha256
        result['native_serial_utf8'] = [
            serial_utf8_case(util, raw, inline)
            for raw, inline in ((b'A-bC012', True), (b'A-bC012', False),
                                 ('Mixed-Ä字'.encode('utf-8'), False),
                                 (bytes(range(1, 256)), False))
        ]
        result['canonical_serial_digests'] = [
            serial_digest_case(util, serial)
            for serial in (b'abc', b'ABC', b'A-bC012', bytes(range(1, 256)))
        ]
        assert result['canonical_serial_digests'][0] == '900150983cd24fb0d6963f7d28e17f72'
    return result


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('smartphone_integrator', type=Path)
    parser.add_argument('libcomm', type=Path)
    parser.add_argument('--libutil', type=Path)
    args = parser.parse_args()
    print(json.dumps(verify(args.smartphone_integrator, args.libcomm, args.libutil), indent=2))
