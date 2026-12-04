#!/usr/bin/env python3
"""Check compiled P5092 controller registration binding against pinned COMM symbols.

Synthetic idle objects; no native constructor, broker, worker or HU execution.
Failure must preserve the complete caller API and every native object byte.
"""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import sys
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.inspect_p5092_comm_runtime import DynamicELF, COMM_HASH
from tools.firmware.emulate_p5092_si_manager import Machine, OBJECT, EXECUTE, STOP
from tools.firmware.inspect_p5092_si_context import SI_HASH
from tools.firmware.inspect_p5092_loader import plt_import


def verify_registry_layout(si_path):
    """Execute actual registry store and app factory dispatch, not a C layout mock.

    Allocator/SharedPtr/typed-constructor boundaries are mocked. This establishes
    slot/app/instance mapping, not full native startup or COMM readiness on HU.
    """
    from unicorn.arm_const import UC_ARM_REG_R4, UC_ARM_REG_R5, UC_ARM_REG_R6
    si = SavedELF(si_path, SI_HASH)
    cases = []
    # Literal independent expectations: app0 -> service2; app2 -> service4.
    for app, slot, instance in ((0, 0x58, 2), (2, 0x60, 4)):
        m = Machine(si)
        registry, table, wrapper = OBJECT + 0x30, OBJECT + 0x1000, OBJECT + 0x1200
        m.put(registry, table)
        m.put(table + 28, 0x168204)
        calls = []
        def factory():
            calls.append(m.args()[:2])
            m.ret(wrapper)
        m.calls[0x168204] = factory
        m.calls[0x149554] = lambda: m.u.reg_write(m.pc, STOP)
        m.u.reg_write(UC_ARM_REG_R4, app)
        m.u.reg_write(UC_ARM_REG_R5, registry + app * 4)
        m.u.reg_write(UC_ARM_REG_R6, registry)
        m.run(0x149538)
        assert calls == [(registry, app)]
        assert m.get(OBJECT + slot) == wrapper
        # Stock registry connects after constructing/storing the wrapper.
        assert plt_import(si, si.arm_bl_target(0x149494)) == '_ZN4comm5Proxy7connectEv'
        assert si.word(0x149498) == 0xe3500000  # Zero accepted by registry.
        connects = []
        def connect():
            connects.append(m.args()[0]); m.ret(0)
        m.calls[0x115430] = connect
        m.calls[0x149498] = lambda: m.u.reg_write(m.pc, STOP)
        m.u.reg_write(UC_ARM_REG_R5, registry + app * 4)
        m.run(0x149488)
        assert connects == [wrapper]

        m = Machine(si)
        def allocate():
            assert m.args()[0] == 12
            m.ret(wrapper)
        def shared_copy():
            out, source, _, _ = m.args()
            m.u.mem_write(out, bytes(m.u.mem_read(source, 8)))
            m.ret(out)
        constructed = []
        def construct():
            target, actual_instance, reply, _ = m.args()
            listener = m.get(m.u.reg_read(m.sp))
            assert (target, actual_instance, reply, listener) == (
                wrapper, instance, OBJECT + 0xcc8, registry)
            constructed.append(actual_instance)
            m.u.reg_write(m.pc, STOP)
        m.calls[0x115778] = allocate
        m.calls[0x115928] = shared_copy
        m.calls[0x1679cc] = construct
        m.run(0x168204, registry, app)
        assert constructed == [instance]
        cases.append({'app': app, 'controller_slot': hex(slot), 'service_instance': instance,
                      'stock_explicit_connect_after_construction': True})
    return {'saved_si_sha256': SI_HASH, 'cases': cases,
            'scope': verify_registry_layout.__doc__}


def verify(comm_path, oracle_path):
    comm = DynamicELF(SavedELF(comm_path, COMM_HASH))
    elf = SavedELF(oracle_path, hashlib.sha256(oracle_path.read_bytes()).hexdigest())
    dynamic, m = DynamicELF(elf), Machine(elf)
    base = 0x4000000
    wrong_symbol = [None]

    def copy():
        destination, source, size, _ = m.args()
        m.u.mem_write(destination, bytes(m.u.mem_read(source, size)))
        m.ret(destination)

    def fill():
        destination, value, size, _ = m.args()
        m.u.mem_write(destination, bytes([value & 255]) * size)
        m.ret(destination)

    def symbol():
        handle, name, _, _ = m.args()
        assert handle == 2
        name = bytes(m.u.mem_read(name, 128)).split(b'\0')[0].decode()
        m.ret(base + comm.symbol(name)['value'] + (4 if name == wrong_symbol[0] else 0))

    callbacks = {'memcpy': copy, 'memset': fill, 'dlsym': symbol}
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
        return m.run(dynamic.symbol(name)['value'], *args)

    controller, outer, proxy, service = OBJECT, OBJECT + 0x1000, OBJECT + 0x1100, OBJECT + 0x1200
    objects = bytearray(0x1400)
    m.u.mem_write(controller, bytes(objects))
    for at, value in (
            (controller + 0x728, OBJECT + 0x1300), (controller + 0x72c, OBJECT + 0x1310),
            (controller + 0x58, outer), (outer, 0x1c0e30), (outer + 4, proxy),
            (proxy, base + 0xc72f0), (proxy + 0x30, 2), (proxy + 0x18, controller + 0x30),
            (proxy + 0x70, service), (service, 0x1c0250), (service + 0x30, 0),
            (service + 0x48, controller + 0xcc8)):
        m.put(at, value)
    pristine = bytes(m.u.mem_read(controller, len(objects)))
    cases = []

    def check(label, change=None, expected=0, reason=None):
        m.u.mem_write(controller, pristine)
        wrong_symbol[0] = None
        api = call('si_binding_fixture', OBJECT + 0x1800)
        size = m.get(OBJECT + 0x1800)
        if change:
            change()
        before = bytes(m.u.mem_read(api, size))
        native = bytes(m.u.mem_read(controller, len(objects)))
        for diagnostic in (False, True):
            api = call('si_binding_fixture', OBJECT + 0x1800)
            stage_at = OBJECT + 0x1900
            m.put(stage_at, 0)
            if diagnostic:
                result = call('si_p5092_child_registration_bind_diagnostic', api, controller, 2, stage_at)
                tag = m.get(stage_at)
                actual = bytes(m.u.mem_read(tag, 128)).split(b'\0')[0].decode() if tag else None
                assert actual == reason, (label, actual, reason)
            else:
                result = call('si_p5092_child_registration_bind', api, controller, 2)
            assert result == expected, label
            assert bytes(m.u.mem_read(controller, len(objects))) == native, label
            if expected:
                assert call('si_binding_check', controller) == 1, label
            else:
                assert bytes(m.u.mem_read(api, size)) == before, label
        cases.append(label)

    check('idle_registry', expected=1)
    check('borrowed_original', lambda: m.put(controller + 0xccc, outer), 1)
    check('assigned_reply_instance', lambda: m.put(service + 0x30, 0x8001002a), 1)
    for label, at, value, reason in (
            ('no_factory', controller + 0x728, 0, 'registry_factory_missing'),
            ('no_factory_ref', controller + 0x72c, 0, 'registry_factory_reference_missing'),
            ('registry_not_constructed', controller + 0x58, 0, 'registry_original_missing'),
            ('foreign_borrowed', controller + 0xccc, outer + 4, 'registry_foreign_borrowed'),
            ('wrong_outer_table', outer, 0, 'registry_outer_vtable'),
            ('no_proxy', outer + 4, 0, 'registry_proxy_missing'),
            ('wrong_proxy_table', proxy, 0, 'registry_proxy_vtable'),
            ('wrong_service_id', proxy + 0x30, 3, 'registry_service_instance'),
            ('wrong_listener', proxy + 0x18, controller, 'registry_listener'),
            ('no_service', proxy + 0x70, 0, 'registry_reply_missing'),
            ('wrong_service_table', service, 0, 'registry_reply_vtable'),
            ('wrong_reply', service + 0x48, controller, 'registry_reply_implementation')):
        check(label, lambda at=at, value=value: m.put(at, value), reason=reason)
    for name, reason in (
            ('_ZN4comm5ProxyC1ERKS0_', 'registry_empty_symbol'),
            ('_ZN4comm5ProxyC1Ev', 'registry_empty_symbol'),
            ('_ZN4comm20TrackedReferenceBaseaSERKS0_', 'registry_assign_symbol'),
            ('_ZN4comm5ProxyD1Ev', 'registry_destroy_symbol'),
            ('_ZN4comm5Proxy10disconnectEv', 'registry_disconnect_symbol'),
            ('_ZN4comm5Proxy7connectEv', 'registry_connect_symbol'),
            ('_ZNK4comm19ServiceRegistration17unregisterServiceEv', 'registry_unregister_symbol'),
            ('_ZTVN4comm12ProxyTrackedE', 'registry_proxy_vtable_symbol')):
        check('moved_symbol:' + name, lambda name=name: wrong_symbol.__setitem__(0, name), reason=reason)
    return {'cases': cases, 'native_bytes_unchanged': True, 'failed_api_unchanged': True,
            'scope': __doc__}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('comm', type=Path)
    parser.add_argument('oracle', type=Path)
    parser.add_argument('--si', type=Path)
    args = parser.parse_args()
    report = verify(args.comm, args.oracle)
    if args.si:
        report['registry_factory_layout'] = verify_registry_layout(args.si)
    print(json.dumps(report, indent=2))
