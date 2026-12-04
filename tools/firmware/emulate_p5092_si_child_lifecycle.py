#!/usr/bin/env python3
"""Hash-pinned common SI child lifecycle decisions; synthetic objects only.

No HU, actual spawn, COMM scheduling, native allocation or live hook changes.
"""
import argparse
import json
from pathlib import Path
import struct
import sys
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.inspect_p5092_si_context import SI_HASH
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.emulate_p5092_si_manager import Machine, OBJECT, STACK, STOP, EXECUTE, GOT
from tools.firmware.inspect_p5092_comm_runtime import DynamicELF

LAUNCH = 0x184b60
START = 0x18aedc
START_SUCCESS = 0x18c0d0
FREE = 0x16a5f0
PROCESS_DEAD = 0x1660e4
CALLBACK = 0x18aaf8
INIT_INFO = 0x16e2dc
APP_CARPLAY = 0
APP_ID_OFFSET = 0x4d8
APP_STATE_OFFSET = 0x4dc
APP_INFO_COUNT_OFFSET = 0x4c8
APP_INFO_POINTERS_OFFSET = 0x4d0
DEFAULT_APP_INFO_OFFSET = 0x420
STATE_PROXY_OFFSET = 0x60
CONTROLLER_PROXY_OFFSET = 0x108
PID_BYTES = 8
CALLBACK_OFFSET = PID_BYTES
PROCESS_OFFSET = CALLBACK_OFFSET + 4
PROCESS_FIELDS_BYTES = PROCESS_OFFSET + 4
STARTING = 1
ERROR_SETUP = 11
STOPPED = 9

def inspect(elf):
    sites = {0x184b64: 0xe5908060, 0x184c7c: 0xe58864dc,
             0x18b6a8: 0xca000288, 0x18c0ec: 0xe580c008,
             0x18c0f8: 0xe582400c, 0x18c100: 0xe1c180f0,
             0x1660f4: 0xe59735e0, 0x166100: 0xe1530001,
             0x18ab38: 0xe1d410b4, 0x169804: 0x8a00000a,
             0x16e624: 0x8affff9f}
    calls = {0x184bc8: START, 0x184c54: START, 0x18b228: 0x115b14,
             0x18b2a8: 0x1158b0, 0x18b6a0: 0x115220,
             0x184c94: 0x1720f0, 0x16615c: FREE,
             0x18767c: INIT_INFO, 0x187688: 0x174acc, 0x187690: 0x174828}
    for at, value in sites.items():
        assert elf.word(at) == value, hex(at)
    for at, dest in calls.items():
        assert elf.arm_bl_target(at) == dest, hex(at)
    dynamic = DynamicELF(elf)
    pid_path_got = GOT + elf.word(0x18be14)
    kind, index = dynamic.relocations[pid_path_got]
    assert dynamic.symbols[index]['name'] == '_ZN10smartphone16CProcessHandling10s_sPidPathE'
    assert struct.unpack('<7I', elf.read(0x1b217c, 28)) == (0, 5, 11, 3, 7, 10, 12)
    return {'instructions': len(sites), 'calls': len(calls), 'service_state_map': [0, 5, 11, 3, 7, 10, 12]}

def silence(m, offset):
    category = OBJECT + 0x7500
    m.put(GOT + offset, category)
    m.put(category + 0x38, 100)

def forbid_usb_reads(m, proxy):
    from unicorn import UC_HOOK_MEM_READ
    def check(uc, access, address, size, value, opaque):
        # Includes the previously proven invalid-index read at proxy+0x226.
        assert not (address < proxy + 0x2b8 and address + size > proxy + 0x226), hex(address)
    m.u.hook_add(UC_HOOK_MEM_READ, check)

def info_map(m, proxy, selection):
    rows, row, other = OBJECT + 0x3000, OBJECT + 0x3200, OBJECT + 0x3400
    m.put(proxy + APP_ID_OFFSET, APP_CARPLAY)
    m.put(proxy + APP_INFO_COUNT_OFFSET, 0 if selection == 'default' else 2)
    m.put(proxy + APP_INFO_POINTERS_OFFSET, rows)
    m.put(rows, other); m.put(rows + 4, row)
    m.put(other, 1); m.put(row, APP_CARPLAY if selection == 'keyed' else 3)
    return row + 8 if selection == 'keyed' else proxy + DEFAULT_APP_INFO_OFFSET

def launch_case(elf, selection, succeeds, existing_pid=0):
    m = Machine(elf); proxy, state = OBJECT, OBJECT + 0x2000
    m.put(state + STATE_PROXY_OFFSET, proxy)
    expected = info_map(m, proxy, selection)
    m.put(expected, existing_pid)
    m.put(proxy + 0x4f4, 0xffffffff)
    m.put(proxy + 0x4e8, 42)
    device, device_pointers = OBJECT + 0x6600, OBJECT + 0x6800
    m.put(proxy + 0x1b8, 1); m.put(proxy + 0x1c0, device_pointers)
    m.put(device_pointers, device); m.put(device, 42)
    m.put(device + 8 + 0x14, 2); m.put(device + 8 + 0x18, 2)
    m.put(proxy + APP_STATE_OFFSET, 17)  # PREPARED, a synthetic entry snapshot.
    category = OBJECT + 0x7200
    m.put(state + 0xb0, category); m.put(category + 0x38, 100)
    singleton = OBJECT + 0x7300; controller = OBJECT + 0x5000
    m.put(GOT + 0xe34, singleton); m.put(singleton, controller)
    calls = []
    def start():
        assert m.args()[:2] == (APP_CARPLAY, expected)
        calls.append('native_start_boundary')
        m.ret(int(succeeds))
    def timer():
        assert m.args()[:3] == (controller + 0xe78, APP_CARPLAY, 2)
        calls.append('startup_timer_type2'); m.ret()
    m.calls[START] = start; m.calls[0x1720f0] = timer
    forbid_usb_reads(m, proxy)
    assert m.run(LAUNCH, state) == int(succeeds)
    assert m.get(proxy + APP_STATE_OFFSET) == (STARTING if succeeds else ERROR_SETUP)
    assert calls == ['native_start_boundary'] + (['startup_timer_type2'] if succeeds else [])
    return {'app_info': selection, 'success': succeeds, 'existing_pid': existing_pid,
            'wlan_device_id': 42, 'usb_index': -1, 'calls': calls, 'usb_table_reads': 0}

def start_success(elf):
    m = Machine(elf); info, callback, process = OBJECT, OBJECT + 0x300, OBJECT + 0x500
    pid_path = OBJECT + 0x700
    m.put(GOT + elf.word(0x18be14), pid_path)
    m.put(STACK + 0x08, callback); m.put(STACK + 0x20, info)
    m.put(STACK + 492 + 32, STOP)  # Original function's saved PC after stack teardown.
    m.u.reg_write(m.regs[0], 4242)
    from unicorn.arm_const import UC_ARM_REG_R4, UC_ARM_REG_R6
    m.u.reg_write(UC_ARM_REG_R4, process); m.u.reg_write(UC_ARM_REG_R6, GOT)
    calls = []
    def register():
        assert m.args() == (pid_path, 1, 4242, 0)
        assert (m.get(m.u.reg_read(m.sp)), m.get(m.u.reg_read(m.sp) + 4)) == (9, 1)
        calls.append('pid_path_helper_boundary'); m.ret()
    m.calls[0x15c8e0] = register
    assert m.run(START_SUCCESS, 4242) == 1
    assert bytes(m.u.mem_read(info, PID_BYTES)) == struct.pack('<q', 4242)
    assert m.get(info + CALLBACK_OFFSET) == callback and m.get(info + PROCESS_OFFSET) == process
    return {'pid': 4242, 'pid_bytes': PID_BYTES, 'calls': calls, 'native_spawn_executed': False}

def free_case(elf, selection):
    m = Machine(elf); proxy = OBJECT
    info = info_map(m, proxy, selection)
    callback, process, vtable = OBJECT + 0x5000, OBJECT + 0x5200, OBJECT + 0x5400
    m.u.mem_write(info, struct.pack('<qII', 4242, callback, process))
    m.put(callback, vtable); m.put(process, vtable); m.put(vtable + 4, EXECUTE)
    silence(m, 0x6e4); calls = []
    def release():
        calls.append(m.args()[0]); m.ret()
    m.calls[EXECUTE] = release
    m.run(FREE, proxy, APP_CARPLAY)  # Return is not an API result here.
    assert calls == [callback, process]
    assert bytes(m.u.mem_read(info, PROCESS_FIELDS_BYTES)) == b'\0' * PROCESS_FIELDS_BYTES
    return {'app_info': selection, 'release_order': ['callback', 'process'], 'fields_zeroed': True}

def callback_case(elf, exited, killed):
    m = Machine(elf); callback, event = OBJECT, OBJECT + 0x300
    m.put(callback + 4, APP_CARPLAY)
    m.u.mem_write(event, bytes((int(exited), int(killed))))
    silence(m, elf.word(0x18abf4)); calls = []
    def notify():
        assert m.args()[:2] == (callback + 8, APP_CARPLAY)
        calls.append('process_dead_app_id_only'); m.ret()
    m.calls[0x12af98] = notify
    m.run(CALLBACK, callback, event)
    assert calls == (['process_dead_app_id_only'] if exited else []), (exited, killed, calls)
    return {'actually_exited': exited, 'killed': killed, 'payload': 'app_id', 'calls': calls}

def init_info_case(elf, mode, opaque_string=False):
    m = Machine(elf); proxy, row, pointers, out = OBJECT, OBJECT + 0x2000, OBJECT + 0x2500, OBJECT + 0x3000
    m.put(proxy + 0x1b8, 1); m.put(proxy + 0x1c0, pointers); m.put(pointers, row)
    m.put(row, 42); m.put(row + 8 + 0x14, 2)  # WLAN record, not a USB slot.
    m.put(proxy + 0x4f4, 0xffffffff); m.put(proxy + 0x410, mode)
    m.put(proxy + 0x3d4, 2)  # Actual HU connector field, independent of transport.
    expected_string = b'S' * 0x28 if opaque_string else b'\0' * 0x28
    m.u.mem_write(out + 0x10, expected_string)
    silence(m, elf.word(0x16e6a8)); forbid_usb_reads(m, proxy)
    m.run(INIT_INFO, proxy, 42, out)
    assert m.get(out + 0xc) == 2
    assert bytes(m.u.mem_read(out + 0x10, 0x28)) == expected_string
    return {'run_mode': mode, 'usb_index': -1, 'usb_table_reads': 0,
            'opaque_prior_string': opaque_string, 'string_left_unchanged': True}

def process_dead_case(elf, matching):
    m = Machine(elf); controller, state = OBJECT, OBJECT + 0x2000
    proxy = controller + CONTROLLER_PROXY_OFFSET
    info = info_map(m, proxy, 'keyed')
    m.u.mem_write(info, struct.pack('<qII', 9999, 0, 0))
    silence(m, elf.word(0x166188)); silence(m, 0x6e4)
    vtable = OBJECT + 0x6000; m.put(state, vtable); m.put(vtable + 0x3c, EXECUTE)
    calls = []
    m.calls[0x165188] = lambda: m.ret(state)
    def notify():
        assert m.args()[0] == state and m.get(m.args()[1]) == STOPPED
        calls.append('state_STOPPED'); m.ret()
    m.calls[EXECUTE] = notify
    m.run(PROCESS_DEAD, controller, APP_CARPLAY if matching else 1)
    assert m.get(info) == (0 if matching else 9999)
    assert calls == (['state_STOPPED'] if matching else [])
    return {'matching_app': matching, 'current_pid_before': 9999,
            'current_pid_after': m.get(info), 'calls': calls, 'pid_compared': False}

def verify(path):
    elf = SavedELF(path, SI_HASH)
    check = inspect(elf)
    m = Machine(elf)
    app_name = elf.string(m.run(0x172c04, APP_CARPLAY))
    assert app_name == 'CARPLAY', app_name
    names = {str(i): elf.string(m.run(0x172d4c, i)) for i in range(21)}
    return {'sha256': elf.sha256, 'checks': check, 'state_names': names,
            'carplay_app': {'id': APP_CARPLAY, 'native_name': app_name},
            'launch': [launch_case(elf, s, okay) for s in ('keyed', 'default', 'missing') for okay in (False, True)] + [launch_case(elf, 'keyed', True, 9999)],
            'start_success_tail': start_success(elf),
            'free': [free_case(elf, s) for s in ('keyed', 'default')],
            'callback': [callback_case(elf, exited, killed) for exited, killed in ((False, False), (True, False), (True, True))],
            'init_info': [init_info_case(elf, mode, prior) for mode in (0, 3) for prior in (False, True)],
            'process_dead': [process_dead_case(elf, matching) for matching in (False, True)],
            'warning': 'Same-app stale process-dead can clear the new PID; app ID is not launch identity.',
            'mocked': ['process launch', 'startup timer', 'PID path helper', 'object release', 'event dispatch'],
            'hu_access': 'none', 'live_lifecycle_enabled': False}

if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('smartphone_integrator', type=Path)
    print(json.dumps(verify(parser.parse_args().smartphone_integrator), indent=2))
