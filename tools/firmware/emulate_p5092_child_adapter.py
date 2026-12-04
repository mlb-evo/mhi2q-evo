#!/usr/bin/env python3
"""Compiled P5092 child adapter with saved launch/build/stop/free ARM. No HU.

OS spawn, COMM/service registration, Unicode assignment, publication, state
transition and barrier proofs are explicit mocks, never runtime coverage.
"""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import sys
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.emulate_p5092_si_manager import Machine, OBJECT, STACK, STOP, EXECUTE, GOT
from tools.firmware.inspect_p5092_si_context import SI_HASH
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.inspect_p5092_comm_runtime import DynamicELF


def usb_replug_connect(m, si, running, controller, proxy):
    """Execute stock Running connect after compiled adapter cleanup.

    Detection/preparation IO and activation queue are boundary mocks. Stock
    busy detection and connect routing execute; a new USB row is admitted.
    In particular do not mock 0x183f20: it checks app ID, not core state.
    """
    assert si.arm_bl_target(0x188130) == 0x183f20
    assert si.word(0x183f24) == 0xe59304d8
    calls = []
    for query in (0x16924c, 0x169488, 0x168f7c, 0x169508):
        m.calls[query] = lambda: m.ret(1)
    m.calls[0x17d1e4] = lambda: m.ret(0)  # No pending stock deactivation.
    m.calls[0x168dec] = lambda: m.ret()
    m.calls[0x172c04] = lambda: m.ret(OBJECT + 0x7000)
    m.calls[0x19baac] = lambda: m.ret()
    m.calls[0x1153b8] = lambda: m.ret()

    def init():
        assert m.args()[:3] == (running, 0, 42)
        calls.append('fresh_usb_preparation')
        m.ret()

    def activate():
        assert m.args()[:2] == (controller + 0x10a8, 0)
        calls.append('stock_activation_queue')
        m.ret()

    def reject():
        calls.append(('rejected', m.args()[1]))
        m.ret()

    m.calls[0x185bd4] = init
    m.calls[0x1800a0] = activate
    m.calls[0x180cd0] = reject
    # This represents a newly detected/reinserted USB row. The old session's
    # four global selection fields must already have been released by cleanup.
    assert m.get(proxy + 0x4d8) == 0xffffffff and m.get(proxy + 0x4dc) == 0
    assert m.get(proxy + 0x4e8) == 0 and m.get(proxy + 0x4f4) == 0xffffffff
    m.run(0x188060, running, 42, 0)
    assert calls == ['fresh_usb_preparation', 'stock_activation_queue'], calls
    # Independent negative controls: merely setting STOPPED leaves app busy.
    for previous_core in (16, 9):
        m.put(proxy + 0x4d8, 0)
        m.put(proxy + 0x4dc, previous_core)
        m.put(proxy + 0x4e8, 42)
        calls.clear()
        m.run(0x188060, running, 42, 0)
        assert calls == [('rejected', 6)], calls
    return {'stock_connect_after_usb_cleanup': 'fresh_preparation_and_activation',
            'negative_controls': 'selected app with PREPARING or STOPPED rejects with code 6',
            'scope': 'compiled cleanup + stock ARM busy/connect; USB/OS/COMM IO mocked'}


def verify(si_path, oracle_path, kill_ok=True, conflict=False, registration_failure=False, changed=False,
           missing_service=False, replaced_service=False, lost_service=False, binding_change=False,
           changed_proxy_gate=False, changed_watchdog_gate=False, changed_usb_gate=False, watchdog_case=None, channel_case=None, deferred_usb=False):
    si = SavedELF(si_path, SI_HASH)
    elf = SavedELF(oracle_path, hashlib.sha256(oracle_path.read_bytes()).hexdigest())
    dynamic = DynamicELF(elf)
    m = Machine(si)
    si_dynamic = DynamicELF(si)
    for slot in si_dynamic.relocations:
        try:
            m.put(slot, si_dynamic.relocated_word(slot))
        except ValueError as error:
            if 'External relocation' not in str(error) and 'Unmapped address' not in str(error):
                raise
    m.u.mem_map(0x1000000, 0x40000)
    for address, offset, size in elf.segments:
        m.u.mem_write(address, elf.raw[offset:offset + size])
    def copy():
        a, b, n, _ = m.args()
        m.u.mem_write(a, bytes(m.u.mem_read(b, n))); m.ret(a)
    def compare():
        a, b, n, _ = m.args()
        m.ret(int(bytes(m.u.mem_read(a, n)) != bytes(m.u.mem_read(b, n))))
    def clear():
        a, b, n, _ = m.args()
        m.u.mem_write(a, bytes([b & 255]) * n); m.ret(a)
    external = {'memcpy': copy, 'memcmp': compare, 'memset': clear,
                'pthread_self': lambda: m.ret(42),
                'pthread_equal': lambda: m.ret(int(m.args()[0] == m.args()[1])),
                'pthread_mutex_init': lambda: m.ret(0), 'pthread_mutex_lock': lambda: m.ret(0),
                'pthread_mutex_unlock': lambda: m.ret(0), 'cp_log_printf': lambda: m.ret(), 'cp_log_puts': lambda: m.ret(),
                'dlsym': lambda: m.ret(0x1c5910)}
    for slot in dynamic.relocations:
        m.put(slot, dynamic.relocated_word(slot))
    for at in range(0, dynamic.tags.get(2, 0), 8):
        slot, info = struct.unpack('<II', elf.read(dynamic.tags[23] + at, 8))
        symbol = dynamic.symbols[info >> 8]
        if symbol['section']:
            m.put(slot, symbol['value'])
        else:
            assert symbol['name'] in external, symbol['name']
            target = EXECUTE + len(m.calls) * 4
            m.put(slot, target); m.calls[target] = external[symbol['name']]
    def run(name, *args):
        target = dynamic.symbol(name)['value']
        m.u.reg_write(m.sp, STACK); m.u.reg_write(m.lr, STOP)
        for reg, value in zip(m.regs, args): m.u.reg_write(reg, value)
        try:
            m.u.emu_start(target, STOP, count=300000)
        except Exception as error:
            raise RuntimeError('%s pc=%#x args=%r' % (name, m.u.reg_read(m.pc), m.args())) from error
        assert m.u.reg_read(m.pc) == STOP
        return m.u.reg_read(m.regs[0])
    controller, proxy = OBJECT, OBJECT + 0x108
    initialized, running = OBJECT + 0x2000, OBJECT + 0x2400
    row, row_vector = OBJECT + 0x3000, OBJECT + 0x3300
    app_row, app_vector = OBJECT + 0x3800, OBJECT + 0x3b00
    category = OBJECT + 0x7000
    m.put(category + 0x38, 100)
    m.put(running + 0xb0, category)
    for offset in (0x6e4, 0x8b4, 0xc30): m.put(GOT + offset, category)
    m.put(0x1c5910, controller); m.put(GOT + 0xe34, 0x1c5910)
    m.put(controller + 0x11d0, 1)
    m.put(controller + 0x11d8 + 4, initialized); m.put(controller + 0x11d8 + 8, running)
    m.put(initialized, 0x1c17b8); m.put(running, 0x1c1888)
    m.put(initialized + 0x60, proxy); m.put(running + 0x60, proxy)
    m.put(controller + 0x734, OBJECT + 0x5000)
    m.put(proxy + 0x4d8, 0xffffffff); m.put(proxy + 0x4f4, 0xffffffff)
    m.put(proxy + 0x1b8, 1); m.put(proxy + 0x1bc, 1); m.put(proxy + 0x1c0, row_vector)
    m.put(row_vector, row); m.put(row, 42)
    m.put(row + 8 + 0x14, 2); m.put(row + 8 + 0x18, 2)
    m.put(proxy + 0x4c8, 1); m.put(proxy + 0x4cc, 1); m.put(proxy + 0x4d0, app_vector)
    m.put(app_vector, app_row); m.put(app_row, 0)
    m.put(proxy + 0x3d4, 2)
    m.put(controller + 0xccc, OBJECT + 0x5600)  # Synthetic tracked service proxy, not live COMM.
    # Native wrapper walks outer+4 -> ProxyTracked+4 index -> peer table.
    tracked, peer, peer_vtable = OBJECT + 0x5700, OBJECT + 0x5900, OBJECT + 0x5a00
    m.put(OBJECT + 0x5600 + 4, tracked)
    m.put(tracked + 4, 0)
    m.put(tracked + 18 * 4, peer)
    m.put(peer, peer_vtable)
    m.put(peer_vtable + 12, EXECUTE + 0x300)
    requests = []
    def watchdog_request():
        assert m.args()[0] == peer
        requests.append(struct.unpack('<h', struct.pack('<H', m.args()[1] & 0xffff))[0])
        m.ret(int(watchdog_case == 'send_failure'))  # Nonzero is failed submission.
    m.calls[EXECUTE + 0x300] = watchdog_request
    trace = []
    media = controller + 0x10a8
    m.put(media + 0x28, proxy)
    m.put(media + 0x34, 0xffffffff)
    for offset in (0x38, 0x40, 0x48):
        m.u.mem_write(media + offset, bytes.fromhex('ffffffffffffffff'))

    def usb_finalize():
        assert m.args()[:3] == (media, 0, 0)
        assert m.get(proxy + 0x4d8) == 0 and m.get(proxy + 0x4f4) == 0
        assert m.get(app_row + 8) == 0  # No live child survives into port finalization.
        trace.append('mock_usb_finalize')
        m.put(media + 0x30, 2)
        m.put(media + 0x34, 2)
        m.u.mem_write(media + 0x38, bytes.fromhex('7856341201000000'))
        m.ret()
    m.calls[0x17fc38] = usb_finalize

    def finish_usb_cleanup():
        if deferred_usb in ('handler_busy', 'handler_conflict'):
            if deferred_usb == 'handler_busy':
                m.put(media + 0x30, 1)
            else:
                m.put(media + 0x28, 0)
            assert run('si_child_native_cleanup') == 2 and status()[4] == 1
            assert 'mock_usb_finalize' not in trace
            assert m.get(proxy + 0x4d8) == 0 and m.get(proxy + 0x4f4) == 0
            return False
        assert run('si_child_native_cleanup') == 2
        assert trace.count('mock_usb_finalize') == 1
        assert m.get(proxy + 0x4d8) == 0 and m.get(proxy + 0x4f4) == 0
        assert run('si_child_native_cleanup') == 2  # Pending native SwitchPort job.
        assert trace.count('mock_usb_finalize') == 1
        m.put(media + 0x30, 0)
        if deferred_usb == 'undrained':
            assert run('si_child_native_cleanup') == 2 and status()[4] == 1
            assert m.get(proxy + 0x4d8) == 0 and m.get(proxy + 0x4f4) == 0
            return False
        m.put(media + 0x34, 0xffffffff)
        m.u.mem_write(media + 0x38, bytes.fromhex('ffffffffffffffff'))
        assert run('si_child_native_cleanup') == 2  # Old native AO reports still precede the fence.
        assert m.get(proxy + 0x4d8) == 0 and trace.count('mock_usb_finalize') == 1
        run('si_child_native_finalization_fence', 1)
        assert run('si_child_native_cleanup') == 1
        return True

    def spawn():
        assert m.args()[:2] == (0, app_row + 8)
        trace.append('mock_spawn')
        m.u.reg_write(m.pc, dynamic.symbol('si_child_native_process_start')['value'])
    m.calls[0x18aedc] = spawn
    def timer_arm():
        assert m.args()[0:2] == (controller + 0xe78, 0)
        assert m.args()[2] in (1, 2)
        trace.append('mock_watchdog_timer' if m.args()[2] == 1 else 'mock_startup_timer')
        m.ret()
    m.calls[0x1720f0] = timer_arm
    def timer_cancel():
        assert m.args()[0:2] == (controller + 0xe78, 0)
        trace.append('mock_timer_cancel'); m.ret()
    m.calls[0x17182c] = timer_cancel
    def send_failure_job():
        assert m.args()[0] == controller + 0xcc8 + 0x20
        assert m.get(m.args()[1]) == 30  # Independent saved wrapper's literal job value.
        trace.append('mock_untagged_send_failure_job')
        m.u.reg_write(m.regs[0], m.get(m.args()[1]))
        m.u.reg_write(m.pc, dynamic.symbol('si_child_native_legacy_job')['value'])
    m.calls[0x1281d4] = send_failure_job
    m.calls[0x115208] = lambda: m.ret(0)
    def select():
        assert m.args()[:2] == (controller + 0xcc8, 0)
        trace.append('mock_service_select'); m.ret()
    def init():
        assert m.args()[:2] == (controller + 0xcc8, running + 0x24)
        assert m.get(running + 0x30) == 2
        assert bytes(m.u.mem_read(running + 0x34, 40)) == bytes(40)
        trace.append('mock_init_request'); m.ret()
    def setup():
        assert m.args()[0] == controller + 0xcc8
        trace.append('mock_setup_request'); m.ret()
    m.calls[0x17454c] = select; m.calls[0x174acc] = init; m.calls[0x174828] = setup
    def kill():
        assert m.args()[:2] == (m.get(app_row + 8 + 12), 0)
        trace.append('mock_kill_success' if kill_ok else 'mock_kill_failure'); m.ret(int(kill_ok))
    m.calls[0x115ebc] = kill
    for at in (0x19baac, 0x1967a4, 0x196888, 0x1153b8, 0x115328, 0x15c410):
        m.calls[at] = lambda: m.ret()
    def status():
        run('si_child_native_status', OBJECT + 0x6000)
        return struct.unpack('<6I', m.u.mem_read(OBJECT + 0x6000, 24))
    if changed or changed_proxy_gate or changed_watchdog_gate or changed_usb_gate:
        site = 0x17fda4 if changed_usb_gate else (0x174498 if changed_watchdog_gate else (0x1669a4 if changed_proxy_gate else 0x18b6a8))
        m.u.mem_write(site, struct.pack('<I', si.word(site) ^ 1))
        assert run('si_child_native_initialize', controller, row) == 0 and not trace
        return {'usb_finalize_body_gate_rejection' if changed_usb_gate else
                'watchdog_body_gate_rejection' if changed_watchdog_gate else
                'proxy_lost_body_gate_rejection' if changed_proxy_gate else
                'deep_start_body_gate_rejection': True}
    assert run('si_child_native_initialize', controller, row) == 1
    assert run('si_child_native_start', 1, 42) == 0 and not trace  # No transport/producer proof.
    run('si_child_native_proofs', 1, 1, 0)
    assert run('si_child_native_admit', 0, 42) == 0
    m.put(row + 8 + 0x14, 1)
    m.put(controller + 0x11d0, 2); m.put(proxy + 0x4d8, 0)
    m.put(proxy + 0x4dc, 17); m.put(proxy + 0x4e8, 42)
    assert run('si_child_native_admit', 0, 42) == 0
    m.put(proxy + 0x4f4, 0)
    assert run('si_child_native_admit', 0, 42) == 1 and not trace
    if deferred_usb:
        saved_core = 17
        if deferred_usb == 'prepared_event':
            # Execute the real PREPARED branch. It calls launch with stored
            # PREPARING=16, not a stored PREPARED=17 snapshot.
            assert si.arm_bl_target(0x186e84) == 0x184b60
            saved_core = 16
            m.put(proxy + 0x4dc, saved_core)
            assert run('si_child_native_admit', 0, 42) == 0
            def prepared_launch():
                assert m.args()[0] == running and m.get(proxy + 0x4dc) == 16
                m.u.reg_write(m.pc, dynamic.symbol('si_child_native_prepared_launch')['value'])
            m.calls[0x184b60] = prepared_launch
            # Notification fanout is a boundary mock; controller dispatch and
            # the Running state handler execute their saved ARM instructions.
            m.calls[0x128200] = lambda: m.ret()
            run('si_child_native_prepared_event', controller)
            del m.calls[0x184b60]
            assert m.get(proxy + 0x4dc) == saved_core
        else:
            assert run('si_child_native_reserve_usb', 42) == 1
            assert run('si_child_native_prepare_reserved') == 1
        assert not trace and status()[0] == 1 and m.get(app_row + 8) == 0
        # Native launch caller writes STARTING after accepting the deferred
        # request. Admission now fails, but the actual prepared context remains.
        m.put(proxy + 0x4dc, 1)
        assert run('si_child_native_admit', 0, 42) == 0
        assert run('si_child_native_prepare_reserved') == 1 and not trace
        if deferred_usb == 'cancel':
            assert run('si_child_native_stop') == 1 and m.get(app_row + 8) == 0
            assert run('si_child_native_cleanup') == 2
            assert m.get(proxy + 0x4d8) == 0 and m.get(proxy + 0x4f4) == 0
            run('si_child_native_proofs', 1, 1, 1)
            finish_usb_cleanup()
            assert not any('mock_kill' in entry for entry in trace)
            return {'deferred_usb_cancel_without_pid': True,
                    'replug': usb_replug_connect(m, si, running, controller, proxy)}
        assert run('si_child_native_launch_reserved') == 1 and status()[0] == 2
        descriptor = OBJECT + 0x7400
        assert run('si_child_native_descriptor', descriptor, 56) == 56
        frame = bytes(m.u.mem_read(descriptor, 56))
        assert frame[:8] == bytes.fromhex('43534d3101010000')
        assert struct.unpack('>4I4Q', frame[8:]) == (4242, 42, 2, 0, 1, 2, 1, 1)
        if deferred_usb == 'prepared_event':
            # Match the HU capture: USB setup and media have completed before
            # unplug, not just process spawn followed by early cancellation.
            # USB slot -> Unicode endpoint conversion is a boundary mock,
            # matching the existing WLAN fixture's mocked string assignment.
            m.calls[0x115274] = lambda: m.ret(m.args()[0])
            run('si_child_native_report', 2)
            assert status()[0] == 3
            run('si_child_native_report', 5)
            run('si_child_native_report', 3)
            assert status()[0] == 5 and m.get(proxy + 0x4dc) == 5
        assert run('si_child_native_stop') == 1
        assert run('si_child_native_cleanup') == 2  # The live child still owns the selection.
        assert m.get(proxy + 0x4d8) == 0 and m.get(proxy + 0x4f4) == 0
        run('si_child_native_exit')
        assert run('si_child_native_cleanup') == 2  # Process exit alone is not the barrier.
        assert m.get(proxy + 0x4d8) == 0 and m.get(proxy + 0x4f4) == 0
        run('si_child_native_proofs', 1, 1, 1)
        if not finish_usb_cleanup():
            return {'usb_finalize_refused': deferred_usb, 'selection_retained': True}
        if deferred_usb == 'prepared_event':
            assert run('si_child_native_admit', 0, 42) == 0  # Delivery grant was cleared.
        return {'deferred_usb_native_context': True, 'no_spawn_during_retirement': True,
                'caller_starting_write_supported': True, 'actual_launch_executed': True,
                'prepared_event_with_stored_preparing': deferred_usb == 'prepared_event',
                'replug': usb_replug_connect(m, si, running, controller, proxy)}
    m.put(row + 8 + 0x14, 2); m.put(controller + 0x11d0, 1)
    m.put(proxy + 0x4d8, 0xffffffff); m.put(proxy + 0x4dc, 0)
    m.put(proxy + 0x4e8, 0); m.put(proxy + 0x4f4, 0xffffffff)
    # A busy keyed process, foreign default reference, pending dump or missing
    # keyed CarPlay row must fail before calling native launch.
    for address, value in ((app_row + 8, 77), (proxy + 0x420 + 12, 99),
                           (proxy + 0x20, 77), (app_row, 1)):
        previous = m.get(address); m.put(address, value)
        assert run('si_child_native_start', 1, 42) == 0 and not trace
        m.put(address, previous)
    m.put(proxy + 0x4c8, 2); m.put(proxy + 0x4cc, 2); m.put(app_vector + 4, app_row)
    assert run('si_child_native_start', 1, 42) == 0 and not trace
    m.put(proxy + 0x4c8, 1); m.put(proxy + 0x4cc, 1)
    if channel_case:
        assert run('si_child_native_enable_channel') == 1
    assert run('si_child_native_start', 1, 42) == 1
    assert m.get(proxy + 0x4dc) == 1 and status()[0] == 2
    descriptor = OBJECT + 0x7400
    assert run('si_child_native_descriptor', descriptor, 56) == 56
    # Independent literal wire layout: WLAN2 and physical connector2 coexist;
    # USB slot remains absent. Neither value is derived from the other.
    frame = bytes(m.u.mem_read(descriptor, 56))
    assert frame[:8] == bytes.fromhex('43534d3101020000')
    assert struct.unpack('>4I4Q', frame[8:]) == (4242, 42, 2, 0xffffffff, 1, 2, 1, 1)
    saved_slot = m.get(proxy + 0x4f4)
    m.put(proxy + 0x4f4, 0)
    assert run('si_child_native_descriptor', descriptor, 56) == 0
    assert bytes(m.u.mem_read(descriptor, 56)) == frame
    m.put(proxy + 0x4f4, saved_slot)
    if conflict:
        m.put(app_row + 8, 9999)
        assert run('si_child_native_descriptor', descriptor, 56) == 0
        assert run('si_child_native_stop') == 0
        assert not any('mock_kill' in entry for entry in trace)
        run('si_child_native_exit')
        assert m.get(app_row + 8) == 9999 and status()[4] == 1
        assert run('si_child_native_cleanup') == 2
        return {'foreign_pid_preserved': True, 'restart_quarantined': True}
    run('si_child_native_save')
    assert run('si_child_native_start', 1, 42) == 0
    m.u.mem_write(running + 0x34, b'S' * 40)  # Prior USB endpoint object is a mock sentinel.
    if registration_failure or missing_service or binding_change:
        if missing_service:
            m.put(controller + 0xccc, 0)
        elif binding_change:
            run('si_child_native_proofs', 1, 2, 0)
        else:
            run('si_child_native_proofs', 1, 0, 0)
        run('si_child_native_report', 2)
        assert status()[0] == 6 and status()[2:4] == (0, 0)
        assert not any('request' in entry for entry in trace)
        assert bytes(m.u.mem_read(running + 0x34, 40)) == b'S' * 40
        assert run('si_child_native_teardowns') == int(binding_change)
        failure = ('missing_proxy_before_rpc' if missing_service else
                   'binding_change_closed_before_rpc' if binding_change else
                   'registration_failure_before_rpc')
        return {failure: True}
    if channel_case == 'parameters_first':
        assert run('si_child_native_channel_event', 0) == 2
        assert status()[0] == 2 and not any('request' in entry for entry in trace)
    elif channel_case == 'lost_before_proxy':
        assert run('si_child_native_channel_event', 1) == 2
        assert status()[0] == 6 and any('mock_kill' in entry for entry in trace)
        assert not any('request' in entry for entry in trace)
        return {'channel': channel_case, 'init_setup_suppressed': True}
    assert run('si_child_native_report', 2) == 2
    assert m.get(proxy + 0x4dc) == 4 and status()[2] == 1
    assert trace.count('mock_init_request') == 1 and trace.count('mock_setup_request') == 1
    if channel_case == 'proxy_first':
        # The exact COMM event already started init/setup. Late parameter ACK
        # must not trigger another native submission or change child phase.
        assert run('si_child_native_channel_event', 0) == 2
        assert status()[0] == 3 and trace.count('mock_init_request') == 1
    run('si_child_native_report', 2)
    assert trace.count('mock_init_request') == 1
    if channel_case:
        if channel_case == 'lost_after_proxy':
            assert run('si_child_native_channel_event', 1) == 2
            assert status()[0] == 6 and any('mock_kill' in entry for entry in trace)
        else:
            assert status()[0] == 3 and trace.count('mock_init_request') == 1
            assert run('si_child_native_stop') == 1
        run('si_child_native_exit')
        run('si_child_native_proofs', 1, 1, 1)
        run('si_child_native_channel_drained', 0)
        assert run('si_child_native_cleanup') == 2
        run('si_child_native_channel_drained', 1)
        assert run('si_child_native_cleanup') == 1
        return {'channel': channel_case, 'comm_only_start_trigger': True,
                'channel_drain_required_before_restore': True}
    if replaced_service or lost_service:
        changed_proxy = 0 if lost_service else OBJECT + 0x5800
        m.put(controller + 0xccc, changed_proxy)
        run('si_child_native_report', 5)
        assert status()[0] == 6 and status()[3] == 0
        assert m.get(proxy + 0x4dc) == 4
        assert any('mock_kill' in entry for entry in trace)
        run('si_child_native_exit')
        run('si_child_native_proofs', 1, 1, 1)
        assert run('si_child_native_cleanup') == 1
        assert m.get(controller + 0xccc) == changed_proxy
        return {'lost_proxy_ack_rejected' if lost_service else 'replacement_proxy_ack_rejected': True,
                'process_cleanup_available': True, 'changed_proxy_preserved': True}
    if watchdog_case == 'disabled':
        m.put(app_row + 8 + 0x5c, 1)
    run('si_child_native_report', 5)
    assert status()[0] == 4  # Watchdog submission cannot report media started.
    assert requests == ([] if watchdog_case == 'disabled' else [1])
    if watchdog_case:
        ping = lambda cookie, state: run('si_child_native_watchdog', cookie & 0xffffffff, state)
        tick = lambda: run('si_child_native_watchdog_timer')
        if watchdog_case == 'disabled':
            tick(); assert status()[0] == 4 and not requests
        elif watchdog_case == 'healthy':
            ping(1, 1); assert requests == [1]
            tick(); assert requests == [1, 2] and status()[0] == 4
            ping(1, 2); assert status()[0] == 4  # Old fatal response is ignored.
            ping(2, 1); tick(); assert requests == [1, 2, 3]
        elif watchdog_case == 'signed_boundary':
            ping(1, 1)
            run('si_child_native_watchdog_counter', 32767)
            tick(); assert requests == [1, -32768]
            ping(32768, 1); tick(); assert status()[0] == 6  # Wrong sign extension.
        elif watchdog_case == 'signed_ok':
            ping(1, 1)
            run('si_child_native_watchdog_counter', 32767)
            tick(); ping(-32768, 1); tick()
            assert requests == [1, -32768, -32767] and status()[0] == 4
        elif watchdog_case == 'cookie_exhaustion':
            ping(1, 1)
            run('si_child_native_watchdog_counter', 65535)
            tick(); assert requests == [1] and status()[0] == 6
        elif watchdog_case == 'stopped':
            run('si_child_native_stop'); before = list(trace)
            ping(1, 1); tick()
            assert status()[0] == 6 and requests == [1] and trace == before
        elif watchdog_case == 'proxy_replaced':
            m.put(controller + 0xccc, OBJECT + 0x5800)
            ping(1, 1); assert status()[0] == 6 and requests == [1]
        elif watchdog_case in ('nok', 'decoder_nok'):
            ping(1, 2 if watchdog_case == 'nok' else 4)
            assert status()[0] == 6 and requests == [1]
        else:
            if watchdog_case == 'unknown': ping(1, 0)
            elif watchdog_case == 'none': ping(1, 3)
            elif watchdog_case == 'invalid': ping(1, 99)
            elif watchdog_case == 'wrong_cookie': ping(2, 1)
            elif watchdog_case == 'wrong_error': ping(2, 4)
            elif watchdog_case == 'send_failure':
                assert trace.count('mock_untagged_send_failure_job') == 1
                assert run('si_child_native_legacy_job_result') == 3
            elif watchdog_case != 'timeout': raise AssertionError(watchdog_case)
            assert status()[0] == 4
            tick(); assert status()[0] == 6 and requests == [1]
        assert status()[3] == 1  # No synthetic media start from watchdog.
        if status()[0] == 6:
            assert trace[-2:] == ['mock_timer_cancel',
                                   'mock_kill_success' if kill_ok else 'mock_kill_failure']
        return {'watchdog': watchdog_case, 'requests': requests, 'phase': status()[0],
                'native_wrapper_executed': True, 'timer_registration': 'mocked'}
    run('si_child_native_report', 3)
    assert status()[0] == 5 and status()[3] == 2
    assert run('si_child_native_stop') == 1 and m.get(app_row + 8) == 4242
    assert run('si_child_native_cleanup') == 2  # Kill is not exit, even if it returned true.
    run('si_child_native_exit')
    assert bytes(m.u.mem_read(app_row + 8, 16)) == bytes(16)
    assert status()[3] == 4 and status()[5] == 9 and not status()[4]
    assert run('si_child_native_cleanup') == 2  # Still waiting for native producer/AO barrier.
    run('si_child_native_proofs', 1, 1, 1)
    assert run('si_child_native_cleanup') == 1 and m.get(proxy + 0x4d8) == 0xffffffff
    assert run('si_child_native_start', 1, 42) == 1
    assert run('si_child_native_stale') == 3 and m.get(app_row + 8) == 4242
    assert run('si_child_native_stale_watchdog') == 3 and requests == [1]
    return {'native_launch_builder_stop_free': 'PASS', 'compiled_adapter_and_core': 'PASS',
            'kill_result': kill_ok, 'old_launch_rejected': True, 'trace': trace,
            'live_runtime_enabled': False, 'scope': __doc__, 'si_sha256': SI_HASH}


def verify_comm_startup(si_path, oracle_path):
    si = SavedELF(si_path, SI_HASH)
    # Stock proxyAlive emits STARTED=2; STARTING=1 branches into init/setup.
    for address, expected in {0x166b40: 0xe3a03002, 0x166b44: 0xe5213004,
                              0x186cf8: 0xe3510001, 0x186cfc: 0x0a00024f}.items():
        assert si.word(address) == expected, hex(address)
    for address, target in ((0x18767c, 0x16e2dc), (0x187688, 0x174acc), (0x187690, 0x174828)):
        assert si.arm_bl_target(address) == target, hex(address)
    cases = ('parameters_first', 'proxy_first', 'proxy_without_parameters_event',
             'lost_before_proxy', 'lost_after_proxy')
    from tools.firmware.emulate_p5092_usb_finalize import verify as verify_usb_finalize
    return {'usb_finalize_native': verify_usb_finalize(si_path), 'stock_proxy_alive_state': 2, 'stock_starting_state': 1,
            'stock_init_call': '0x187688 -> 0x174acc',
            'stock_setup_call': '0x187690 -> 0x174828',
            'cases': [verify(si_path, oracle_path, channel_case=case) for case in cases],
            'usb_replug': [verify(si_path, oracle_path, deferred_usb=case)
                           for case in ('launch', 'cancel', 'prepared_event', 'handler_busy', 'handler_conflict', 'undrained')],
            'scope': 'Pinned stock branch/calls and compiled child adapter; COMM delivery, channel events and OS boundaries mocked'}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('si', type=Path); parser.add_argument('oracle', type=Path)
    args = parser.parse_args()
    scenarios = [verify(args.si, args.oracle, kill_ok) for kill_ok in (True, False)]
    for scenario in ('conflict', 'registration_failure', 'changed', 'missing_service',
                     'replaced_service', 'lost_service', 'binding_change', 'changed_proxy_gate', 'changed_watchdog_gate', 'changed_usb_gate'):
        scenarios.append(verify(args.si, args.oracle, **{scenario: True}))
    for case in ('disabled', 'healthy', 'signed_boundary', 'signed_ok', 'cookie_exhaustion',
                 'stopped', 'proxy_replaced', 'nok', 'decoder_nok', 'unknown', 'none',
                 'invalid', 'wrong_cookie', 'wrong_error', 'timeout', 'send_failure'):
        scenarios.append(verify(args.si, args.oracle, watchdog_case=case))
    for case in ('parameters_first', 'proxy_first', 'proxy_without_parameters_event', 'lost_before_proxy', 'lost_after_proxy'):
        scenarios.append(verify(args.si, args.oracle, channel_case=case))
    for deferred in ('launch', 'cancel', 'prepared_event', 'handler_busy', 'handler_conflict', 'undrained'):
        scenarios.append(verify(args.si, args.oracle, deferred_usb=deferred))
    print(json.dumps(scenarios, indent=2))
