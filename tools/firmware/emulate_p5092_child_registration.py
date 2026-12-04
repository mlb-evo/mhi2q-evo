#!/usr/bin/env python3
"""Execute saved SI reply construction/release and COMM unregister, offline.

Proxy creation/broker, allocation, atomics, SharedPtr and UUID routines are
explicit mocks. This proves generated argument/ownership layout and the native
release decision and retained queued-call reference. This is not broker closure,
full broker concurrency, queue ordering or safe receiver disposal. Optional full
call-event cases execute saved event dispatch/destruction with boundary mocks.
"""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.emulate_p5092_si_manager import Machine, OBJECT, STACK, GOT, EXECUTE
from tools.firmware.inspect_p5092_si_context import SI_HASH
from tools.firmware.inspect_p5092_comm_runtime import DynamicELF, COMM_HASH
from tools.firmware.inspect_p5092_wireless_path import SavedELF

CONSTRUCT = 0x1679cc
RELEASE = 0x167fbc
COMM_BASE = 0x4000000
UNREGISTER = 0xa4a68


def assign_native_reply_instance(m, comm, service, slot=42, agent=1):
    """Actual COMM anonymous-ID allocator/registration store, pool primitive mocked.

    Enter at the register-service instance guard with its dynamic-request value.
    Only the logging branch is skipped after allocation; the native allocator's
    bit composition and native store into the actual service both execute.
    This is not the full broker registration path or a live ID observation.
    """
    from unicorn.arm_const import UC_ARM_REG_R4, UC_ARM_REG_R5, UC_ARM_REG_R7, UC_ARM_REG_R8
    from tools.firmware.emulate_p5092_si_manager import STOP
    got = COMM_BASE + 0xc7948
    agent_at = m.get(got + comm.word(0x1d73c))
    saved_agent = bytes(m.u.mem_read(agent_at, 2))
    m.u.mem_write(agent_at, struct.pack('<H', agent))
    core = OBJECT + 0xa000
    boundaries = (COMM_BASE + 0x8babc, COMM_BASE + 0x294bc, COMM_BASE + 0x28e60)
    old = {at: m.calls.get(at) for at in boundaries}
    def allocate_slot():
        assert m.args()[0] == core + 0x14
        m.ret(slot)
    m.calls[boundaries[0]] = allocate_slot
    m.calls[boundaries[1]] = lambda: m.u.reg_write(m.pc, COMM_BASE + 0x29534)
    m.calls[boundaries[2]] = lambda: m.u.reg_write(m.pc, STOP)
    try:
        m.put(service + 0x30, 0x80000000)
        for reg, value in ((UC_ARM_REG_R4, got), (UC_ARM_REG_R5, core),
                           (UC_ARM_REG_R7, service + 0x1c), (UC_ARM_REG_R8, service)):
            m.u.reg_write(reg, value)
        m.run(COMM_BASE + 0x28e4c)
        assigned = m.get(service + 0x30)
        assert assigned == (0x80000000 | (agent << 16) | slot), hex(assigned)
        return assigned
    finally:
        m.u.mem_write(agent_at, saved_agent)
        for at, callback in old.items():
            if callback is None:
                del m.calls[at]
            else:
                m.calls[at] = callback


def verify(si_path, comm_path, outstanding, oracle_path=None, queued_call=False,
           full_event=False, event_alive=True, owner=False, drop_fence=False,
           replace_slot=False, construct_conflict=False, bad_listener=False, adopt=False,
           revive_original=False, wrong_instance=False, restore_drop_fence=False, restore_foreign_slot=False,
           binding_oracle_path=None, assigned_reply=False, connect_result=0):
    si = SavedELF(si_path, SI_HASH)
    comm = SavedELF(comm_path, COMM_HASH)
    m = Machine(si)
    m.u.mem_map(COMM_BASE, 0x100000)
    for va, offset, size in comm.segments:
        m.u.mem_write(COMM_BASE + va, comm.raw[offset:offset + size])
    # Generated constructor has dynamic vtable/guard/name pointers. Resolve
    # internal data; unknown external data gets disjoint synthetic storage.
    data_next = [OBJECT + 0x6000]
    external = {}
    cd = DynamicELF(comm)
    for elf, base in ((si, 0), (comm, COMM_BASE)):
        dynamic = DynamicELF(elf)
        for slot, (kind, index) in dynamic.relocations.items():
            try:
                value = dynamic.relocated_word(slot) + base
            except ValueError as error:
                if 'Unmapped address' in str(error):
                    # SI has dynamic relocations over zero-initialized BSS.
                    symbol = dynamic.symbols[index]
                    if symbol['section']:
                        m.put(base + slot, base + symbol['value'])
                        continue
                if 'External relocation' not in str(error):
                    if 'Unmapped address' not in str(error):
                        raise
                name = dynamic.symbols[index]['name']
                defined = [s for s in cd.symbols if s['section'] and s['name'] == name]
                if defined:
                    value = COMM_BASE + defined[0]['value']
                else:
                    if name not in external:
                        external[name] = data_next[0]
                        data_next[0] += 0x40
                    value = external[name]
            m.put(base + slot, value)
    registration, reply, listener, factory = (OBJECT + n for n in (0, 0x100, 0x200, 0x300))
    if binding_oracle_path:
        # Native constructor receives the actual controller-relative interfaces.
        # Do not synthesize its resulting wrapper/vptr in the binding test.
        controller = OBJECT + 0x8000
        reply, listener, factory = controller + 0xcc8, controller + 0x30, controller + 0x728
    service = OBJECT + 0x1000
    proxy = OBJECT + 0x2000
    vtable = OBJECT + 0x4000
    trace = []
    native_proxy_vtable = COMM_BASE + cd.symbol('_ZTVN4comm12ProxyTrackedE')['value'] + 8
    # SI exports a weak copy with its own inline destructors and COMM lifecycle
    # PLT methods. The generated constructor selects SI's table, not COMM's.
    native_service_vtable = DynamicELF(si).symbol('_ZTVN4comm10SvcTrackedE')['value'] + 8
    assigned_values = []
    if assigned_reply and not binding_oracle_path:
        scratch = OBJECT + 0xb000
        assigned_values = [assign_native_reply_instance(m, comm, scratch, slot=n) for n in (42, 43)]
        assert assigned_values == [0x8001002a, 0x8001002b]
    assigned_history = []
    def uuid():
        at, first, second, third = m.args()
        tail = [m.get(m.u.reg_read(m.sp) + i * 4) for i in range(7)]
        m.u.mem_write(at, struct.pack('<IIIH6B', first, second, third, *tail))
        m.ret(at)
    def copy_uuid():
        at, source, _, _ = m.args()
        m.u.mem_write(at, bytes(m.u.mem_read(source, 20)))
        m.ret(at)
    def shared_copy():
        at, source, _, _ = m.args()
        m.u.mem_write(at, bytes(m.u.mem_read(source, 12)))
        m.ret(at)
    def atomic(delta):
        at, amount, _, _ = m.args()
        old = m.get(at)
        m.put(at, old + delta * amount)
        m.ret(old)
    def lifecycle():
        at, state, target, _ = m.args()
        m.put(at + 4, state)
        m.put(at + 0x18, target)
        m.ret(at)
    def guard_release():
        m.put(m.args()[0], 1)
        m.ret()
    def construct_proxy():
        at, identity, service_registration, style = m.args()
        tracked = m.get(service_registration + 4)
        assert at == registration and tracked == service and style == 0
        assert m.get(m.u.reg_read(m.sp)) == listener
        assert m.get(m.get(identity) + 0x14) == 2
        assert m.get(service + 0x30) == 0  # reply instance, distinct from service2
        assert m.get(service + 0x48) == reply
        assert bytes(m.u.mem_read(service + 0x4c, 12)) == bytes(m.u.mem_read(factory, 12))
        m.put(registration + 4, proxy)
        m.put(proxy, native_proxy_vtable if oracle_path or binding_oracle_path else vtable)
        if oracle_path or binding_oracle_path:
            m.put(proxy + 0x70, service)
            m.put(proxy + 0x18, listener + 4 if bad_listener else listener)
        m.put(proxy + 0x30, 2)
        m.put(proxy + 0x40, outstanding + 2)
        m.put(vtable + 4, EXECUTE)
        # Proxy retains the service registration; this is an explicit mock,
        # not a claim about how the live broker schedules its last release.
        m.put(service + 0x40, m.get(service + 0x40) + 1)
        if assigned_values:
            assigned = assigned_values[min(len(assigned_history), len(assigned_values) - 1)]
            m.put(service + 0x30, assigned)
            assigned_history.append(assigned)
        trace.append('mock_proxy_create_with_private_reply_and_listener')
        if owner and not adopt and construct_conflict:
            m.put(OBJECT + 0x3500, 0x12345678)
        m.ret(at)
    def request_connect():
        assert m.args()[0] == registration and m.get(registration + 4) == proxy
        trace.append('explicit_proxy_connect')
        if owner and not adopt:
            assert m.get(slot) == registration  # Published/bound before callback.
            if not connect_result:
                m.u.reg_write(m.regs[0], proxy)
                m.u.reg_write(m.pc, oracle.symbol('si_registration_arm_connected_alive')['value'])
                return
        m.ret(connect_result)
    m.calls[COMM_BASE + 0x9e4f4] = request_connect
    def deleting():
        assert m.args()[0] == proxy
        trace.append('native_virtual_final_proxy_release')
        m.ret()
    m.calls.update({0x115934: uuid, 0x115358: copy_uuid,
                    0x115928: shared_copy, 0x115778: lambda: m.ret(service),
                    0x11591c: lifecycle, 0x115670: lambda: atomic(1),
                    0x1152e0: lambda: atomic(-1), 0x1155f8: lambda: m.ret(),
                    0x1159d0: lambda: m.ret(), 0x115a0c: lambda: m.ret(1),
                    0x1154a8: guard_release, 0x115604: lambda: m.ret(),
                    0x115904: construct_proxy, EXECUTE: deleting})
    oracle = None
    if oracle_path:
        compiled = SavedELF(oracle_path, hashlib.sha256(oracle_path.read_bytes()).hexdigest())
        oracle = DynamicELF(compiled)
        m.u.mem_map(0x1000000, 0x20000)
        for va, offset, size in compiled.segments:
            m.u.mem_write(va, compiled.raw[offset:offset + size])
        def copy():
            at, source, count, _ = m.args()
            m.u.mem_write(at, bytes(m.u.mem_read(source, count)))
            m.ret(at)
        def fill():
            at, value, count, _ = m.args()
            m.u.mem_write(at, bytes([value & 255]) * count)
            m.ret(at)
        allocated = [OBJECT + 0x5200]
        def calloc():
            count, size, _, _ = m.args()
            assert count * size <= 0x100
            at = allocated[0]; allocated[0] += 0x100
            assert allocated[0] <= OBJECT + 0x6000
            m.u.mem_write(at, bytes(count * size)); m.ret(at)
        callbacks = {'memcpy': copy, 'memset': fill, 'calloc': calloc, 'free': lambda: m.ret(),
                     'pthread_self': lambda: m.ret(42),
                     'pthread_mutex_init': lambda: m.ret(0),
                     'pthread_mutex_destroy': lambda: m.ret(0),
                     'pthread_equal': lambda: m.ret(int(m.args()[0] == m.args()[1])),
                     'pthread_mutex_lock': lambda: m.ret(),
                     'pthread_mutex_unlock': lambda: m.ret(),
                     'cp_log_printf': lambda: m.ret(), 'cp_log_puts': lambda: m.ret()}
        for slot in oracle.relocations:
            m.put(slot, oracle.relocated_word(slot))
        for at in range(0, oracle.tags.get(2, 0), 8):
            slot, info = struct.unpack('<II', compiled.read(oracle.tags[23] + at, 8))
            symbol = oracle.symbols[info >> 8]
            if symbol['section']:
                m.put(slot, symbol['value'])
            else:
                assert symbol['name'] in callbacks, symbol['name']
                target = EXECUTE + 0x200 + len(m.calls) * 4
                m.put(slot, target)
                m.calls[target] = callbacks[symbol['name']]
    m.put(factory, 0x11223344)
    m.put(factory + 4, 0x55667788)
    m.put(factory + 8, 0x12345678)
    def compiled(name, *args):
        return m.run(oracle.symbol(name)['value'], *args)
    if owner and not adopt:
        assert oracle is not None
        registration = compiled('si_registration_arm_wrapper')
        reply = compiled('si_registration_arm_reply')
        listener = compiled('si_registration_arm_listener')
        slot = OBJECT + 0x3500
        assert compiled('si_registration_arm_open', factory, slot,
                        native_proxy_vtable, native_service_vtable) == int(not construct_conflict and not bad_listener and not connect_result)
        if bad_listener:
            assert compiled('si_registration_arm_retire') == 0
            assert compiled('si_registration_arm_poll') == 0
            assert compiled('si_registration_arm_dispose') == 0
            assert not m.get(slot) and m.get(proxy + 0x40) == outstanding + 2
            return {'mismatched_listener_quarantined_before_publication': True,
                    'native_references_retained': True}
        assert m.get(slot) == (0x12345678 if construct_conflict else registration)
        assert trace.count('explicit_proxy_connect') == int(not construct_conflict)
        replace_slot = replace_slot or construct_conflict
        closed = lambda: compiled('si_registration_arm_native_closed')
        dispose = lambda: compiled('si_registration_arm_dispose')
    else:
        m.put(STACK, listener)  # Fifth constructor argument, ARM EABI.
        m.run(CONSTRUCT, registration, 2, reply, factory)
        closed = lambda: compiled('si_native_lifetime_arm_closed')
        dispose = lambda: compiled('si_native_lifetime_arm_dispose')
    if binding_oracle_path:
        assert not owner and not oracle_path and not adopt
        # Keep the real constructor's wrapper/reply object intact and place that
        # wrapper in the independently proven app0 slot. Only the broker's proxy
        # creation remains the existing explicit boundary mock above.
        m.put(controller + 0x58, registration)
        observed_vtable = m.get(registration)
        assert observed_vtable == 0x1c0e30, hex(observed_vtable)
        assigned_instance = assign_native_reply_instance(m, comm, service) if assigned_reply else None
        if assigned_reply:
            assert assigned_instance == 0x8001002a
        binding = SavedELF(binding_oracle_path, hashlib.sha256(binding_oracle_path.read_bytes()).hexdigest())
        bd = DynamicELF(binding)
        binding_base = 0x1000000
        m.u.mem_map(binding_base, 0x20000)
        for va, offset, size in binding.segments:
            m.u.mem_write(binding_base + va, binding.raw[offset:offset + size])
        def copy_binding():
            out, source, size, _ = m.args()
            m.u.mem_write(out, bytes(m.u.mem_read(source, size)))
            m.ret(out)
        def fill_binding():
            out, value, size, _ = m.args()
            m.u.mem_write(out, bytes([value & 255]) * size)
            m.ret(out)
        def dlsym_binding():
            handle, name, _, _ = m.args()
            assert handle == 2
            name = bytes(m.u.mem_read(name, 128)).split(b'\0')[0].decode()
            m.ret(COMM_BASE + cd.symbol(name)['value'])
        callbacks = {'memcpy': copy_binding, 'memset': fill_binding, 'dlsym': dlsym_binding}
        for slot in bd.relocations:
            m.put(binding_base + slot, binding_base + bd.relocated_word(slot))
        for offset in range(0, bd.tags.get(2, 0), 8):
            slot, info = struct.unpack('<II', binding.read(bd.tags[23] + offset, 8))
            item = bd.symbols[info >> 8]
            if item['section']:
                target = binding_base + item['value']
            else:
                assert item['name'] in callbacks, item['name']
                target = EXECUTE + 0x2000 + len(m.calls) * 4
                m.calls[target] = callbacks[item['name']]
            m.put(binding_base + slot, target)
        def bind_call(name, *args):
            return m.run(binding_base + bd.symbol(name)['value'], *args)
        size_at, stage_at = OBJECT + 0x7000, OBJECT + 0x7004
        api = bind_call('si_binding_fixture', size_at)
        api_size = m.get(size_at)
        ranges = ((controller, 0x1000), (registration, 12), (service, 0x80), (proxy, 0x100))
        def native_snapshot():
            return [bytes(m.u.mem_read(at, size)) for at, size in ranges]
        before = native_snapshot()
        assert bind_call('si_p5092_child_registration_bind_diagnostic', api, controller, 2, stage_at) == 1
        assert not m.get(stage_at)
        assert bind_call('si_binding_check', controller) == 1
        assert native_snapshot() == before
        # The previous expected vptr must now be rejected without changing
        # either the caller API or the native objects.
        bind_call('si_binding_fixture', size_at)
        m.put(registration, 0x1c0e78)
        before_api = bytes(m.u.mem_read(api, api_size))
        before = native_snapshot()
        assert bind_call('si_p5092_child_registration_bind_diagnostic', api, controller, 2, stage_at) == 0
        tag = bytes(m.u.mem_read(m.get(stage_at), 128)).split(b'\0')[0]
        assert tag == b'registry_outer_vtable'
        assert bytes(m.u.mem_read(api, api_size)) == before_api and native_snapshot() == before
        return {'actual_constructor_outer_vtable': hex(observed_vtable),
                'native_assigned_reply_instance': hex(assigned_instance) if assigned_instance is not None else None,
                'constructed_registration_accepted_by_compiled_binding': True,
                'previous_wrong_vtable_refused': True, 'native_objects_unchanged': True,
                'scope': 'Actual saved ARM typed constructor and compiled binding; broker/proxy creation and libc boundaries mocked'}
    if adopt:
        assert owner and oracle is not None
        old_wrapper = registration
        original_slot, slot, expected = OBJECT + 0x3a00, OBJECT + 0x3500, OBJECT + 0x4f00
        m.put(original_slot, old_wrapper); m.put(slot, old_wrapper)
        for offset, value in enumerate((native_proxy_vtable, native_service_vtable, listener, reply)):
            m.put(expected + offset * 4, value)
        m.calls[COMM_BASE + 0x15004] = lambda: atomic(1)
        m.calls[COMM_BASE + 0x14b78] = lambda: atomic(-1)
        def assign_original():
            m.u.reg_write(m.pc, COMM_BASE + 0xa4c78)
        m.calls[COMM_BASE + 0x150f4] = assign_original
        if wrong_instance:
            m.put(proxy + 0x30, 1)
        assert compiled('si_registration_arm_adopt', original_slot, slot, expected) == int(not wrong_instance)
        if wrong_instance:
            assert m.get(old_wrapper + 4) == proxy and m.get(slot) == old_wrapper
            assert m.get(proxy + 0x40) == outstanding + 2
            assert compiled('si_registration_arm_retire') == 0
            return {'foreign_service_instance_refused_before_transfer': True}
        registration = compiled('si_registration_arm_wrapper')
        assert m.get(registration + 4) == proxy and not m.get(old_wrapper + 4)
        assert m.get(original_slot) == old_wrapper and not m.get(slot)
        closed = lambda: compiled('si_registration_arm_native_closed')
        dispose = lambda: compiled('si_registration_arm_dispose')
        # Execute the actual contiguous stock registry lookup past app2. Keep
        # its empty outer wrapper; NULL would stop lookup before later apps.
        registry, registry_vtable = OBJECT + 0x39d0, OBJECT + 0x3c00
        m.put(registry, registry_vtable)
        later_proxy = OBJECT + 0x3e60
        notifications = []
        for index in (0, 1, 3):
            outer = OBJECT + 0x3d00 + index * 0x20
            inner = OBJECT + 0x3e00 + index * 0x20
            m.put(registry + 0x28 + index * 4, outer)
            m.put(outer, vtable); m.put(outer + 4, inner)
        m.put(vtable + 8, EXECUTE + 0x440)
        m.calls[EXECUTE + 0x440] = lambda: m.ret(1)
        m.put(registry_vtable + 32, EXECUTE + 0x444)
        def registry_alive():
            assert m.args()[:2] == (registry, 3)
            notifications.append(3); m.ret()
        m.calls[EXECUTE + 0x444] = registry_alive
        m.put(m.get(GOT + 0x8b0) + 0x38, 100)
        def scan():
            m.put(STACK, later_proxy + 0x1c)  # Fifth native Identity argument.
            m.run(0x1497c4, registry, later_proxy)
        scan(); assert notifications == [3]
        m.put(original_slot, 0)
        scan(); assert notifications == [3]  # Native lookup truncated at NULL.
        m.put(original_slot, old_wrapper)
        scan(); assert notifications == [3, 3]
        trace.append('actual_registry_scan_preserves_apps_after_empty_carplay_reference')
    assert m.get(service + 0x40) == 2  # Constructor's temporary has released.
    if oracle_path:
        if not owner:
            assert m.get(service) == native_service_vtable
            assert m.run(oracle.symbol('si_native_lifetime_arm_bind')['value'], proxy, service,
                         native_proxy_vtable, native_service_vtable) == 1
        assert closed() == 0
        # Actual saved ProxyTracked/SvcTracked D0 bodies run. Their UUID,
        # SharedPtr, OS lifecycle cleanup and heap delete are explicit mocks.
        for at in (0x154b4, 0x14f68):
            m.calls[COMM_BASE + at] = lambda: m.ret()
        def life_destroy():
            trace.append('mock_lifecycle_cleanup:' + hex(m.args()[0]))
            m.ret()
        def heap_delete():
            trace.append('mock_native_heap_delete:' + hex(m.args()[0]))
            m.ret()
        m.calls[COMM_BASE + 0x159f4] = life_destroy
        m.calls[COMM_BASE + 0x14de8] = heap_delete
        m.calls[COMM_BASE + 0x14b78] = lambda: atomic(-1)
        m.calls[0x115dc0] = life_destroy
        m.calls[0x1154d8] = heap_delete
    # Native ServiceRegistration::unregisterService marks +44 then asks Core.
    # No receiver destructor/refcount release occurs at this boundary.
    service_registration = proxy + 0x6c if owner else OBJECT + 0x3500
    core = OBJECT + 0x3600
    core_vtable = OBJECT + 0x3800
    m.put(service_registration, vtable)
    m.put(service_registration + 4, service)
    m.put(vtable + 12, EXECUTE + 4)
    m.put(core, core_vtable)
    m.put(core_vtable + 36, EXECUTE + 8)
    m.put(core_vtable + 24, EXECUTE + 12)
    def disconnect():
        assert m.args()[:2] == (core, registration)
        assert m.get(slot) == (0x12345678 if replace_slot else 0)
        trace.append('mock_core_disconnect_after_service_unregister'); m.ret()
    m.calls[EXECUTE + 12] = disconnect
    calls = [0]
    def dead():
        assert m.args()[0] == service_registration
        calls[0] += 1
        m.ret(int(calls[0] > 1))
    def unregister():
        assert m.args()[:2] == (core, service_registration)
        trace.append('mock_core_unregister')
        m.ret()
    m.calls[COMM_BASE + 0x15004] = lambda: atomic(1)
    m.calls[COMM_BASE + 0x153ac] = lambda: m.ret(core)
    m.calls[EXECUTE + 4] = dead
    m.calls[EXECUTE + 8] = unregister
    event = OBJECT + 0x4500
    if queued_call:
        assert oracle is not None
        # Synthetic collector/tree/input event, actual native dispatch and
        # TrackedReference assignment. Heap/SharedPtr and AO enqueue stay mocks.
        # ServiceInfo borrows the registration while the live proxy pins it;
        # collector construction/destruction and its own refs are not modeled.
        collector, node, service_info = OBJECT + 0x4800, OBJECT + 0x4900, OBJECT + 0x4a00
        call_shared, ao, stub = OBJECT + 0x4b00, OBJECT + 0x4c00, OBJECT + 0x4d00
        m.put(service_info + 12, vtable); m.put(service_info + 16, service)
        m.put(service_info + 0x30, node)
        m.put(node + 4, 7)
        m.put(node + 8, vtable); m.put(node + 12, stub)
        m.u.mem_write(node + 0x18, b'\x01')  # Active: actual AO enqueue branch.
        m.put(call_shared, vtable); m.put(call_shared + 4, event)
        m.put(service_info, vtable); m.put(service_info + 4, ao)
        # The registry used for dispatch is +0xc; +0 is the destination AO.
        m.put(COMM_BASE + cd.tags[3] + 0x670, collector)
        m.put(collector + 0x38, 100)  # Disable native diagnostic-only branches.
        m.calls[COMM_BASE + 0x14e18] = shared_copy
        def tracked_assign():
            m.u.reg_write(m.pc, COMM_BASE + 0xa4c78)
        m.calls[COMM_BASE + 0x150f4] = tracked_assign
        m.calls[COMM_BASE + 0x15364] = shared_copy
        def enqueue_call():
            assert m.args()[0] == ao
            assert m.get(m.args()[1] + 4) == event
            assert m.get(event + 0x40) == service
            assert m.get(service + 0x40) == 3  # Retained before publication.
            trace.append('mock_ao_enqueue_after_actual_service_reference_retained')
            m.ret()
        m.calls[COMM_BASE + 0x15880] = enqueue_call
        assert m.run(COMM_BASE + 0x384f4, service_info, 7, call_shared) == 0
        assert m.get(event + 0x34) == stub and m.get(event + 0x40) == service
        assert m.get(service + 0x40) == 3
        if full_event:
            # Actual concrete CallEvent table from the saved ELF. Event storage
            # is synthetic; its full constructor/transport parser is not run:
            # D1=4b674, D0=4b558, execute=4b4f8, calls=45ba4.
            assert cd.relocated_word(0xc60fc) == 0x4b558
            assert cd.relocated_word(0xc6100) == 0x4b4f8
            m.put(event, COMM_BASE + 0xc60f8)
            m.u.mem_write(event + 0x16, struct.pack('<H', 21))
            stub_table = OBJECT + 0x4e00
            m.put(stub, stub_table)
            m.put(stub_table + 4, EXECUTE + 0x400)
            def invoke_stub():
                assert m.args()[:2] == (stub, 21)
                assert m.get(service + 0x40) == 3
                trace.append('mock_generated_stub_dispatch_with_retained_service')
                m.ret(0)
            m.calls[EXECUTE + 0x400] = invoke_stub
            # OS-backed lifecycle liveness is an explicit boundary mock. Test
            # both branches of the real concrete execute body.
            alive_entry = m.get(m.get(service) + 8)
            assert alive_entry not in m.calls
            m.calls[alive_entry] = lambda: m.ret(int(event_alive))
            m.run(COMM_BASE + 0x4b4f8, event)
            del m.calls[alive_entry]
            assert trace.count('mock_generated_stub_dispatch_with_retained_service') == int(event_alive)
    references = m.get(service + 0x40)
    if owner:
        if replace_slot:
            m.put(slot, 0x12345678)
        assert compiled('si_registration_arm_retire') == int(not replace_slot)
        assert compiled('si_registration_arm_retire') == int(not replace_slot)  # Idempotent.
        assert m.get(slot) == (0x12345678 if replace_slot else 0)
        if adopt:
            assert not m.get(old_wrapper + 4) and m.get(original_slot) == old_wrapper
        assert trace.count('mock_core_unregister') == 1
        if adopt:
            m.put(slot, old_wrapper)  # Boundary: an older queued native proxyAlive writes CCC.
    else:
        m.run(COMM_BASE + UNREGISTER, service_registration)
        assert m.get(service + 0x44) == 1 and m.get(service + 0x40) == references
        m.run(RELEASE, registration)
    assert m.get(proxy + 0x40) == outstanding + 1
    if oracle:
        assert closed() == int(outstanding == 0 and not queued_call)
        if outstanding:
            # Synthetic last external reference; broker/event destruction is
            # not modeled. Execute the actual native final release decision.
            last_reference = OBJECT + 0x3900
            m.put(last_reference + 4, proxy)
            m.put(proxy + 0x40, 2)
            m.run(RELEASE, last_reference)
        if queued_call:
            assert m.get(service + 0x40) == 2
            assert closed() == 0
            if not owner:
                assert compiled('si_native_lifetime_arm_wakes') == 1
            else:
                assert compiled('si_registration_arm_poll') == 0
            assert dispose() == 0
            # Execute the concrete event D0 or its tracked-reference field
            # destructor, as selected by this scenario.
            if full_event:
                m.run(COMM_BASE + 0x4b558, event)
                trace.append('actual_complete_call_event_destructor')
            else:
                m.run(COMM_BASE + 0x1fcc4, event + 0x3c)
                trace.append('actual_event_field_reference_destructor')
        assert closed() == 1
        if not owner:
            assert compiled('si_native_lifetime_arm_wakes') == 2
        deletion_order = (proxy, service) if queued_call else (service, proxy)
        if full_event:
            deletion_order += (event,)
        assert [s for s in trace if s.startswith('mock_native_heap_delete:')] == [
            'mock_native_heap_delete:' + hex(obj) for obj in deletion_order]
        if owner:
            if adopt and revive_original:
                m.put(old_wrapper + 4, 0x12345678)  # Foreign replacement, not a retained old ref.
            if replace_slot:
                assert compiled('si_registration_arm_poll') == 0 and dispose() == 0
                assert m.get(slot) == 0x12345678
                return {'foreign_borrowed_proxy_preserved': True,
                        'native_retirement_completed': bool(closed()),
                        'source_quarantined': True}
            assert compiled('si_registration_arm_poll') == 0  # Fence queued, no ACK yet.
            assert dispose() == 0
            assert compiled('si_registration_arm_dispatch', 1) == 1  # Normal wake is not fence.
            assert compiled('si_registration_arm_reports') == 0  # Queued provisional ACK retired.
            assert compiled('si_registration_arm_poll') == 0
            assert compiled('si_registration_arm_dispatch', int(not drop_fence)) == 1
            if drop_fence or revive_original:
                assert compiled('si_registration_arm_poll') == 0 and dispose() == 0
                if revive_original:
                    assert m.get(old_wrapper + 4) == 0x12345678 and m.get(slot) == old_wrapper
            else:
                assert compiled('si_registration_arm_poll') == 1
                if adopt:
                    assert not m.get(slot)  # Only old empty CCC residue cleared after fence.
                if not adopt:
                    assert dispose() == 0  # Native process source still bound.
                    compiled('si_registration_arm_quiesce')
                assert dispose() == 1
                if adopt:
                    registration = old_wrapper
                    before = trace.count('mock_proxy_create_with_private_reply_and_listener')
                    if restore_foreign_slot:
                        m.put(slot, 0x12345678)
                        assert compiled('si_registration_arm_restore', factory, listener, reply) == 0
                        assert m.get(slot) == 0x12345678 and not m.get(old_wrapper + 4)
                        assert trace.count('mock_proxy_create_with_private_reply_and_listener') == before
                    else:
                        assert compiled('si_registration_arm_restore', factory, listener, reply) == 0
                        assert m.get(original_slot) == old_wrapper and m.get(old_wrapper + 4) == proxy
                        assert m.get(slot) == 0  # No remote manager: disconnected is valid.
                        if connect_result:
                            assert compiled('si_registration_arm_restore', factory, listener, reply) == 0
                            assert trace.count('explicit_proxy_connect') == 1
                            assert trace.count('mock_proxy_create_with_private_reply_and_listener') == before + 1
                            return {'original_connect_refusal_quarantined': True,
                                    'native_result_raw': connect_result,
                                    'reconstruction_and_connect_attempted_once': True}
                        assert trace.count('mock_proxy_create_with_private_reply_and_listener') == before + 1
                        assert compiled('si_registration_arm_restore', factory, listener, reply) == 0
                        assert trace.count('mock_proxy_create_with_private_reply_and_listener') == before + 1
                        assert compiled('si_registration_arm_dispatch', int(not restore_drop_fence)) == 1
                        assert compiled('si_registration_arm_restore', factory, listener, reply) == int(not restore_drop_fence)
                        assert compiled('si_registration_arm_restore', factory, listener, reply) == int(not restore_drop_fence)
                        assert trace.count('mock_proxy_create_with_private_reply_and_listener') == before + 1
                        assert trace.count('explicit_proxy_connect') == 1
                        trace.append('original_typed_registration_recreated_once_without_remote_manager')
        else:
            assert dispose() == 1
    else:
        assert ('native_virtual_final_proxy_release' in trace) == (outstanding == 0)
    if assigned_reply and adopt and not restore_foreign_slot and not revive_original and not replace_slot and not drop_fence:
        assert assigned_history == [0x8001002a, 0x8001002b], assigned_history
    return {'assigned_reply_instances': [hex(n) for n in assigned_history],
            'outstanding_proxy_references': outstanding,
            'trace': trace, 'unregister_releases_receiver': False,
            'compiled_final_release_adapter': bool(oracle),
            'queued_call_service_reference': queued_call,
            'full_call_event_destruction': full_event,
            'call_event_liveness_boundary': event_alive if full_event else None,
            'connect_result_raw': connect_result, 'explicit_connect_calls': trace.count('explicit_proxy_connect'),
            'owned_registration': owner, 'original_reference_transferred': adopt,
            'deleted_fence_rejected': drop_fence, 'revived_original_preserved': revive_original,
            'safe_receiver_disposal_proven': False}


def verify_assigned_reply_lifecycle(si_path, comm_path, oracle_path):
    cases = [verify(si_path, comm_path, n, oracle_path, owner=True, adopt=adopt,
                    queued_call=True, full_event=True, assigned_reply=True)
             for adopt in (False, True) for n in (0, 3)]
    cases.append(verify(si_path, comm_path, 0, oracle_path, owner=True,
                        bad_listener=True, assigned_reply=True))
    cases.append(verify(si_path, comm_path, 0, oracle_path, owner=True, adopt=True,
                        wrong_instance=True, assigned_reply=True))
    cases.append(verify(si_path, comm_path, 0, oracle_path, owner=True,
                        queued_call=True, full_event=True, assigned_reply=True, connect_result=37))
    cases.append(verify(si_path, comm_path, 0, oracle_path, owner=True, adopt=True,
                        queued_call=True, full_event=True, assigned_reply=True, connect_result=37))
    return {'cases': cases, 'scope': 'Native allocation executed; proxy/broker construction boundaries mocked. Private open and original adopt/restore accept assigned reply IDs while rejecting wrong service/listener.'}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('si', type=Path)
    parser.add_argument('comm', type=Path)
    parser.add_argument('oracle', type=Path, nargs='?')
    parser.add_argument('--owner', action='store_true')
    args = parser.parse_args()
    if args.owner:
        cases = [verify(args.si, args.comm, n, args.oracle, queued_call=True,
                        full_event=True, event_alive=alive, owner=True, drop_fence=drop)
                 for n in (0, 1, 3) for alive in (False, True) for drop in (False, True)]
        cases.append(verify(args.si, args.comm, 0, args.oracle, queued_call=True,
                            full_event=True, owner=True, replace_slot=True))
        cases.append(verify(args.si, args.comm, 0, args.oracle, owner=True,
                            construct_conflict=True))
        cases.append(verify(args.si, args.comm, 0, args.oracle, owner=True, bad_listener=True))
        cases.extend(verify(args.si, args.comm, n, args.oracle, owner=True, adopt=True,
                            queued_call=True, full_event=True, drop_fence=drop)
                     for n in (0, 1, 3) for drop in (False, True))
        cases.append(verify(args.si, args.comm, 0, args.oracle, owner=True, adopt=True,
                            queued_call=True, full_event=True, revive_original=True))
        cases.append(verify(args.si, args.comm, 0, args.oracle, owner=True, adopt=True,
                            wrong_instance=True))
        for flag in ('restore_drop_fence', 'restore_foreign_slot'):
            cases.append(verify(args.si, args.comm, 0, args.oracle, owner=True, adopt=True,
                                queued_call=True, full_event=True, **{flag: True}))
    else:
        cases = [verify(args.si, args.comm, n, args.oracle) for n in (0, 1, 3)]
    if args.oracle and not args.owner:
        cases.extend(verify(args.si, args.comm, n, args.oracle, queued_call=True)
                     for n in (0, 1, 3))
        cases.extend(verify(args.si, args.comm, n, args.oracle, queued_call=True,
                            full_event=True, event_alive=alive)
                     for n in (0, 1, 3) for alive in (False, True))
    print(json.dumps({'cases': cases,
                      'live_broker': False, 'native_ao_barrier': False}, indent=2))
