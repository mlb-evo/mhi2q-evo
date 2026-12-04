#!/usr/bin/env python3
"""Compiled shared-Agent provider initialization/cleanup with actual saved CRCs.

No HU. File reads use local saved bytes; factory, ServiceRegistration, native
memory/loader/OS and owner-shutdown boundary are explicit mocks. No COMM peer,
QNX AO scheduling or actual Agent shutdown is claimed here.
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
from tools.firmware.emulate_p5092_si_manager import Machine, EXECUTE, STACK, STOP, OBJECT


def verify(path, framework, library_root, owner_case=None):
    elf = SavedELF(path, hashlib.sha256(path.read_bytes()).hexdigest())
    dynamic = DynamicELF(elf)
    m = Machine(elf)
    files = {'/etc/eso/production/framework.json': framework.read_bytes()}
    for name in ('libosal.so', 'libiplcommon.so', 'libutil.so', 'libcomm.so',
                 'factories/libasimmxsmartphoneappproxy.so'):
        files['/eso/lib/' + name] = (library_root / name).read_bytes()
    agent, factory, factory_vtable = OBJECT + 0x1000, OBJECT + 0x2000, OBJECT + 0x2100
    svc_table, reg_table = OBJECT + 0x2200, OBJECT + 0x2300
    m.u.mem_write(agent, b'\xa5' * 0x100)
    streams, symbols, allocations, freed, trace = {}, {}, {}, [], []
    next_heap = [OBJECT + 0x3000]
    reads = []

    def string(at):
        raw = bytearray()
        while m.u.mem_read(at + len(raw), 1) != b'\0':
            raw.extend(m.u.mem_read(at + len(raw), 1))
            assert len(raw) < 512
        return raw.decode()

    def allocate(size):
        at = next_heap[0]
        next_heap[0] += (size + 255) & ~255
        assert next_heap[0] < OBJECT + 0x6000
        m.u.mem_write(at, bytes(size))
        allocations[at] = size
        return at

    def shared(at, pointer):
        m.u.mem_write(at, struct.pack('<III', pointer + 4, pointer, 0))

    def function(callback):
        at = EXECUTE + len(m.calls) * 4
        m.calls[at] = callback
        return at

    def get_ao():
        at, owner, registration, _ = m.args()
        assert owner == factory and m.get(registration + 4)
        shared(at, OBJECT + 0x2400)
        m.ret()

    m.put(factory, factory_vtable)
    m.put(factory_vtable + 16, function(get_ao))

    def forbidden(name):
        raise AssertionError('Borrowed provider invoked owner operation: ' + name)

    def native(name):
        args = m.args()
        if 'createSingleThreadedAOFactory' in name:
            assert args[1] == agent
            assert string(args[2]) in ('asi.media.smartphoneapp.ISmartPhoneApp',
                                       'asi.connectivity.bluetooth.BluetoothSmartphoneIntegration')
            assert string(args[3]) == 'dio_manager'
            shared(args[0], factory)
            trace.append('factory_on_borrowed_agent')
        elif name == '_ZN4comm13LifecycleImplC1ENS_9Lifecycle5StateEPNS_17LifecycleListenerE':
            assert args[1:] == (0, 0, args[3])
        elif name == '_ZN3ipl4UUIDC1Ejjjthhhhhh':
            tail = [m.get(m.u.reg_read(m.sp) + index * 4) for index in range(7)]
            m.u.mem_write(args[0], struct.pack('<IIIH6B', *args[1:], *tail))
        elif name == '_Znwj':
            m.ret(allocate(args[0])); return
        elif name == '_ZN4util20SharedPtrDefaultBaseC1ERKS0_':
            m.u.mem_write(args[0], bytes(m.u.mem_read(args[1], 12)))
        elif name == '_ZN4util20SharedPtrDefaultBaseD1Ev':
            assert 'owner_shutdown_boundary' in trace
            trace.append('shared_destroy')
            m.u.mem_write(args[0], bytes(12))
        elif name == '_ZN4comm19ServiceRegistration15registerServiceEv':
            svc = m.get(args[0] + 4)
            if m.get(svc + 0x30) == 0:
                assert bytes(m.u.mem_read(svc + 0x1c, 20)) == bytes.fromhex(
                    '6d429fe836df0000c94600004db5712527c0309a')
                assert bytes(m.u.mem_read(svc + 0x58, 20)) == bytes.fromhex(
                    '61e660fa04b20000e65800007d93484b8a10b0e4')
                trace.append('bluetooth_reply_registered')
                m.ret(0); return
            assert m.get(svc + 0x30) == 2 and m.get(svc + 0x3c) == 0
            assert bytes(m.u.mem_read(svc + 0x1c, 20)) == bytes.fromhex(
                '6275aeee13dd0000e311000074b3000c29a978ce')
            assert bytes(m.u.mem_read(svc + 0x58, 20)) == bytes.fromhex(
                '49d84fcda9f40000d85d000099b27111e7b7dd27')
            trace.append('smartphone_service_registered')
        elif name == '_ZNK4comm19ServiceRegistration7isAliveEv':
            assert 'smartphone_service_registered' in trace
            m.ret(1); return
        elif name == '_ZN4comm5ProxyC1ERKNS_11TrackedBase12IdentityArgsERKNS_19ServiceRegistrationENS_14InterfaceStyleEPNS_17LifecycleListenerE':
            identity = args[1]
            instance = m.get(identity)
            assert m.get(instance + 20) == 2 and args[3] == 0
            assert bytes(m.u.mem_read(instance, 20)) == bytes.fromhex(
                '1c27ecab528300006b4a0000a5a4a36dfd6f8f02'), bytes(m.u.mem_read(instance, 20)).hex()
            trace.append('bluetooth_proxy_constructed')
        elif name == '_ZN4comm5Proxy7connectEv':
            trace.append('bluetooth_proxy_connected')
        elif name == '_ZN4comm5Proxy10disconnectEv':
            assert 'owner_shutdown_boundary' not in trace
            trace.append('bluetooth_proxy_disconnected')
        elif name == '_ZN4comm5ProxyD1Ev':
            assert 'owner_shutdown_boundary' in trace
            trace.append('bluetooth_proxy_destroyed')
        elif name == '_ZNK4comm19ServiceRegistration17unregisterServiceEv':
            assert 'owner_shutdown_boundary' not in trace
            svc = m.get(args[0] + 4)
            trace.append('bluetooth_reply_withdrawn' if m.get(svc + 0x30) == 0 else
                         'smartphone_service_withdrawn')
        elif name == '_ZN4comm19ServiceRegistrationD1Ev':
            assert 'owner_shutdown_boundary' in trace
            trace.append('registration_destroy')
        else:
            forbidden(name)
        m.ret()

    def external(name):
        a, b, c, d = m.args()
        if name in ('pthread_mutex_init', 'pthread_cond_init', 'pthread_mutex_lock',
                    'pthread_mutex_unlock', 'pthread_cond_signal', 'cp_log_printf', 'cp_log_puts'):
            m.ret(0)
        elif name == 'name_attach':
            assert owner_case and not a and string(b) == 'wcp-dsicarplay-provider' and not c
            trace.append('owner_acquire')
            m.ret(0 if owner_case == 'busy' else OBJECT + 0x2500)
        elif name == 'name_detach':
            assert owner_case == 'endpoint_conflict' and a == OBJECT + 0x2500 and not b
            trace.append('owner_release'); m.ret(0)
        elif name == 'lstat':
            assert owner_case == 'endpoint_conflict' and string(a) == '/dev/eso/dio_manager'
            trace.append('existing_agent_endpoint'); m.ret(0)
        elif name == '__get_errno_ptr':
            m.ret(OBJECT + 0x7000)
        elif name == 'memset':
            m.u.mem_write(a, bytes([b & 255]) * c); m.ret(a)
        elif name == 'memcpy':
            m.u.mem_write(a, bytes(m.u.mem_read(b, c))); m.ret(a)
        elif name == '__aeabi_memclr4':
            m.u.mem_write(a, bytes(b)); m.ret(a)
        elif name == 'calloc':
            m.ret(allocate(a * b))
        elif name == 'free':
            if not a:
                m.ret(); return
            assert a in allocations and a not in freed and a != agent
            assert 'owner_shutdown_boundary' in trace
            freed.append(a)
            m.u.mem_write(a, b'\xdd' * allocations[a]); m.ret()
        elif name == 'cm_now_ms':
            m.u.reg_write(m.regs[1], 0); m.ret(1250)
        elif name == 'clock_gettime':
            m.u.mem_write(b, bytes(8)); m.ret(0)
        elif name == 'fopen':
            key = string(a)
            assert string(b) == 'rb' and key in files
            handle = OBJECT + 0x6000 + len(reads) * 0x10
            streams[handle] = [key, 0]
            reads.append(key); m.ret(handle)
        elif name == 'fread':
            key, offset = streams[d]
            assert b == 1
            data = files[key][offset:offset + c]
            if data:
                m.u.mem_write(a, data)
            streams[d][1] += len(data); m.ret(len(data))
        elif name == 'ferror':
            m.ret(0)
        elif name == 'fclose':
            key, offset = streams.pop(a)
            assert offset == len(files[key]); m.ret(0)
        elif name == 'dlopen':
            assert string(a) in files
            m.ret(1)
        elif name == 'dlsym':
            key = string(b)
            if key not in symbols:
                symbols[key] = (svc_table if key == '_ZTVN4comm10SvcTrackedE' else
                                reg_table if key == '_ZTVN4comm19ServiceRegistrationE' else
                                function(lambda key=key: native(key)))
            m.ret(symbols[key])
        else:
            forbidden(name)

    def imported(name):
        return function(lambda name=name: external(name))

    for address, (kind, index) in dynamic.relocations.items():
        symbol = dynamic.symbols[index]
        if kind in (2, 21) and not symbol['section']:
            m.put(address, imported(symbol['name']) + (elf.word(address) if kind == 2 else 0))
        else:
            m.put(address, dynamic.relocated_word(address))
    for offset in range(0, dynamic.tags.get(2, 0), 8):
        slot, info = struct.unpack('<II', elf.read(dynamic.tags[23] + offset, 8))
        symbol = dynamic.symbols[info >> 8]
        m.put(slot, symbol['value'] if symbol['section'] else imported(symbol['name']))

    def call(name, *args):
        m.u.reg_write(m.sp, STACK); m.u.reg_write(m.lr, STOP)
        for register, value in zip(m.regs, args):
            m.u.reg_write(register, value)
        # Actual CRC loops traverse all saved bytes; no fingerprint bypass.
        m.u.emu_start(dynamic.symbol(name)['value'], STOP, count=800000000)
        assert m.u.reg_read(m.pc) == STOP, name
        return m.u.reg_read(m.regs[0])

    def status():
        call('cm_test_shared_status', OBJECT)
        return struct.unpack('<III', m.u.mem_read(OBJECT, 12))

    call('cm_test_shared_initialize')
    if owner_case:
        assert owner_case in ('busy', 'endpoint_conflict')
        assert call('cm_test_owned_start') == 0 and not reads
        assert status() == (0, 1, 0)
        trace.append('owner_shutdown_boundary')
        call('cm_test_shared_withdraw')
        assert status() == (0, 0, 1) and len(freed) == 1
        assert trace.count('owner_acquire') == 1
        assert trace.count('owner_release') == (owner_case == 'endpoint_conflict')
        return {'owner_case': owner_case, 'trace': trace,
                'no_firmware_loading_on_owner_rejection': True,
                'boundary': 'QNX name_attach/name_detach mocked; kernel death cleanup not emulated'}
    assert call('cm_test_shared_attach', 0) == 0 and not reads
    assert call('cm_test_shared_attach', agent) == 1
    assert len(reads) == len(files) and not streams and status() == (1, 1, 0)
    assert call('cm_test_shared_attach', agent) == 0 and len(reads) == len(files)
    bt_name = '/eso/lib/factories/libasimmxconnectivity_bluetoothproxy.so'
    files[bt_name] = (library_root / 'factories/libasimmxconnectivity_bluetoothproxy.so').read_bytes()
    assert call('cm_test_shared_bluetooth_open') == 1
    assert reads[-1] == bt_name and 'bluetooth_proxy_connected' in trace
    assert call('cm_test_shared_detach') == 0  # Must unregister before owner shutdown.
    call('cm_test_shared_withdraw')
    assert trace.count('smartphone_service_withdrawn') == 1 and not freed
    assert status() == (1, 1, 0)
    trace.append('owner_shutdown_boundary')
    call('cm_test_shared_pending', 1)
    assert call('cm_test_shared_detach') == 0 and status() == (1, 1, 1) and not freed
    call('cm_test_shared_pending', 0)
    assert call('cm_test_shared_detach') == 1 and status() == (1, 0, 1)
    assert len(freed) == 2 and trace.count('registration_destroy') == 2
    assert trace.count('shared_destroy') == 3
    assert trace.count('bluetooth_reply_withdrawn') == 1
    assert trace.count('bluetooth_proxy_destroyed') == 1
    assert call('cm_test_shared_attach', agent) == 0 and len(reads) == len(files)
    assert bytes(m.u.mem_read(agent, 0x100)) == b'\xa5' * 0x100
    return {'oracle_sha256': elf.sha256, 'saved_files_crc_executed': reads, 'trace': trace,
            'second_agent_bootstrap_calls': 0, 'borrowed_agent_untouched': True,
            'pending_events_retain_context': True, 'native_transport': 'not executed',
            'scope': __doc__}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('oracle', type=Path)
    parser.add_argument('framework', type=Path)
    parser.add_argument('library_root', type=Path)
    args = parser.parse_args()
    result = verify(args.oracle, args.framework, args.library_root)
    result['owner_rejections'] = [verify(args.oracle, args.framework, args.library_root, mode)
                                  for mode in ('busy', 'endpoint_conflict')]
    print(json.dumps(result, indent=2))
