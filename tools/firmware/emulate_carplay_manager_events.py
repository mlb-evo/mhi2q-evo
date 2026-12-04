#!/usr/bin/env python3
"""Execute compiled carplay_manager native delivery/watchdog callbacks and lifecycle decisions in ARM.

No HU or firmware libs: mutex operations and memory initialization are mocked.
This checks compiled decisions and callback arguments, not QNX AO scheduling.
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


def verify(path):
    elf = SavedELF(path, hashlib.sha256(path.read_bytes()).hexdigest())
    dynamic = DynamicELF(elf)
    machine = Machine(elf)
    diagnostic_logs = []

    def external(name):
        args = machine.args()
        if name in ('cp_log_printf', 'cp_log_puts'):
            diagnostic_logs.append(bytes(machine.u.mem_read(args[0], 512)).split(b'\0')[0].decode())
            machine.ret(1)
        elif name == 'cm_now_ms':
            machine.u.reg_write(machine.regs[1], 0)
            machine.ret(1250)
        elif name == 'getpid':
            machine.ret(24680)
        elif name == '__get_errno_ptr':
            machine.ret(OBJECT + 0x800)
        elif name == 'clock_gettime':
            machine.u.mem_write(args[1], struct.pack('<II', 1, 250000000))
            machine.ret(0)
        elif name in ('pthread_mutex_lock', 'pthread_mutex_unlock', 'pthread_cond_signal'):
            machine.ret(0)
        elif name == 'calloc':
            assert args[0] * args[1] <= 256
            machine.u.mem_write(OBJECT + 0xa000, bytes(args[0] * args[1]))
            machine.ret(OBJECT + 0xa000)
        elif name == 'free':
            assert args[0] == OBJECT + 0xa000
            machine.ret()
        elif name == 'memset':
            dest, value, size, _ = args
            machine.u.mem_write(dest, bytes([value & 255]) * size)
            machine.ret(dest)
        elif name == 'strcmp':
            left = bytes(machine.u.mem_read(args[0], 256)).split(b'\0', 1)[0]
            right = bytes(machine.u.mem_read(args[1], 256)).split(b'\0', 1)[0]
            machine.ret((left > right) - (left < right))
        elif name == 'memcpy':
            dest, source, size, _ = args
            machine.u.mem_write(dest, bytes(machine.u.mem_read(source, size)))
            machine.ret(dest)
        elif name == '__aeabi_memclr4':
            dest, size, _, _ = args
            machine.u.mem_write(dest, bytes(size))
            machine.ret(dest)
        else:
            raise AssertionError('Unexpected native call: ' + name)

    def import_target(name):
        target = EXECUTE + len(machine.calls) * 4
        machine.calls[target] = lambda name=name: external(name)
        return target

    for address, (kind, index) in dynamic.relocations.items():
        symbol = dynamic.symbols[index]
        if kind in (2, 21) and not symbol['section']:
            target = import_target(symbol['name'])
            machine.put(address, target + (elf.word(address) if kind == 2 else 0))
        else:
            machine.put(address, dynamic.relocated_word(address))
    for offset in range(0, dynamic.tags.get(2, 0), 8):
        slot, info = struct.unpack('<II', elf.read(dynamic.tags[23] + offset, 8))
        assert info & 255 == 22
        symbol = dynamic.symbols[info >> 8]
        machine.put(slot, symbol['value'] if symbol['section'] else import_target(symbol['name']))

    def call(name, args):
        machine.u.reg_write(machine.sp, STACK)
        machine.u.reg_write(machine.lr, STOP)
        for register, value in zip(machine.regs, args):
            machine.u.reg_write(register, value & 0xffffffff)
        machine.u.emu_start(dynamic.symbol(name)['value'], STOP, count=100000)
        assert machine.u.reg_read(machine.pc) == STOP
        return machine.u.reg_read(machine.regs[0])

    bt_cases = (
        ('dispatch_carplay', 1, (1, 2, 2, 1, 0, 1, 1)),
        ('late_epoch_cancelled', 2, (0, 0, 0, 0, 0, 0, 1)),
        ('revoked_before_dispatch', 3, (0, 0, 0, 0, 0, 0, 1)),
        ('not_ready', 4, (0, 0, 0, 0, 0, 0, 1)),
        ('proxy_connect_pending', 5, (0, 0, 0, 0, 0, 1, 1)),
        ('proxy_connect_timeout', 6, (0, 0, 0, 0, 1, 1, 1)),
        ('release_to_nothing', 7, (1, 0, 0, 0, 0, 0, 1)),
        ('revoked_after_dispatch', 8, (1, 0, 0, 0, 0, 0, 1)),
        ('failed_dispatch_still_restores', 9, (2, 2, 0, 0, 0, 0, 1)),
        ('duplicate_no_redispatch', 10, (0, 0, 0, 1, 0, 1, 1)),
    )
    for name, scenario, expected in bt_cases:
        call('cm_test_bluetooth', (scenario, OBJECT))
        actual = struct.unpack('<7I', bytes(machine.u.mem_read(OBJECT, 28)))
        assert actual == expected, (name, actual, expected)

    assert call('cm_test_native_started_publication', (0, 0, 0)) == 0
    assert call('cm_test_native_started_publication', (1, 0, 0)) == 1
    assert call('cm_test_native_started_publication', (0, 1, 0)) == 1
    assert call('cm_test_native_started_publication', (0, 1, 1)) == 0

    cases = (
        ('wired_started_without_proof', (7, 7, 3, 1), 0),
        ('wired_started_current', (7, 7, 3, 5), 1),
        ('wired_started_revoked_ready', (7, 7, 3, 4), 0),
        ('wired_started_revoked_proof', (7, 7, 3, 1), 0),
        ('wired_started_old_epoch', (8, 7, 3, 5), 0),
        ('wireless_started_current', (7, 7, 3, 8), 1),
        ('ready_current', (7, 7, 1, 1), 1),
        ('ready_revoked_same_epoch', (7, 7, 1, 0), 0),
        ('old_epoch', (8, 7, 1, 1), 0),
        ('stopped', (7, 7, 1, 3), 0),
        ('terminal_without_ready', (7, 7, 5, 0), 1),
        ('teardown_without_ready', (7, 7, 4, 0), 1),
        ('error_without_ready', (7, 7, 6, 0), 1),
    )
    for name, args, expected in cases:
        assert call('cm_test_native_event', args) == expected, name
    assert call('cm_test_native_watchdog', (0, 0x1234)) == 1
    assert call('cm_test_native_watchdog', (1, 0x1234)) == 2
    assert call('cm_test_native_watchdog', (0, -17)) == 1
    assert call('cm_test_native_watchdog', (1, -17)) == 2
    lifecycle = (
        ('init_new_context', 1, (8, 1, 0, 0, 0, 0, 0, 2, 1, 1, 0, 0)),
        ('old_role_rejected', 2, (8, 1, 0, 0, 0, 0, 0, 1, 1, 1, 0, 0)),
        ('null_context_invalidates', 3, (8, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0)),
        ('setup_deduplicated', 4, (7, 1, 1, 0, 1, 0, 0, 2, 0, 0, 0, 0)),
        ('teardown_revokes_context', 5, (8, 0, 0, 0, 1, 1, 0, 2, 0, 0, 0, 0)),
        ('client_loss_revokes_context', 6, (8, 0, 0, 0, 1, 0, 1, 2, 0, 0, 0, 1)),
        ('peer_replacement_stops', 7, (8, 0, 0, 0, 1, 0, 1, 2, 0, 0, 0, 0)),
        ('late_setup_rejected', 8, (8, 0, 0, 0, 0, 1, 0, 2, 0, 0, 0, 0)),
        ('new_init_allows_setup', 9, (9, 1, 0, 1, 1, 0, 0, 2, 1, 1, 0, 0)),
        ('extra_client_stops', 10, (7, 0, 0, 0, 1, 0, 1, 2, 0, 0, 0, 0)),
    )
    for name, action, expected in lifecycle:
        diagnostic_logs.clear()
        assert call('cm_test_native_lifecycle', (action, OBJECT)) == 1
        for callback in ('init', 'setup'):
            entries = [i for i, line in enumerate(diagnostic_logs) if 'name=' + callback + ' stage=enter' in line]
            exits = [i for i, line in enumerate(diagnostic_logs) if 'name=' + callback + ' stage=leave' in line]
            assert len(entries) == len(exits) and all(a < b for a, b in zip(entries, exits)), (name, diagnostic_logs)
        actual = struct.unpack('<12I', bytes(machine.u.mem_read(OBJECT, 48)))
        assert actual == expected, (name, actual, expected)
    from unicorn import UcError
    for which, callback in enumerate(('init', 'setup')):
        diagnostic_logs.clear()
        try:
            call('cm_test_native_callback_fault', (which,))
        except UcError:
            pass
        else:
            raise AssertionError('Invalid native self did not fault')
        assert len(diagnostic_logs) == 1 and 'name=' + callback + ' stage=enter' in diagnostic_logs[0]
    return {'wired_bluetooth_cases': [name for name, _, _ in bt_cases],
            'entry_diagnostics_precede_native_dereference': ['init', 'setup'],
            'callback_entry_exit_balanced': True, 'oracle_sha256': elf.sha256, 'delivery_cases': [name for name, _, _ in cases],
            'lifecycle_cases': [name for name, _, _ in lifecycle],
            'watchdog': 'cookie echoed; OK while alive, NOK while stopping',
            'mocked': ['mutex lock/unlock', 'memory initialization/copy', 'diagnostic logging', 'SharedPtr/Proxy copy/destroy'],
            'qnx_ao_scheduling': 'not executed'}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('oracle', type=Path)
    args = parser.parse_args()
    print(json.dumps(verify(args.oracle), indent=2))
