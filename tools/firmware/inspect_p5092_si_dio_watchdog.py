#!/usr/bin/env python3
"""Offline, hash-pinned SI/DIO watchdog evidence; never uses head-unit IPC."""
import argparse
import json
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.inspect_p5092_si_context import SI_HASH
from tools.firmware.inspect_p5092_wireless_path import FILES, SavedELF

SI_SITES = {
    0x1846e0: 0xe92d40f0,  # Abstract sendWatchdogRequest entry.
    0x1847dc: 0xe1c614b4,  # Incremented cookie stored at proxy +0x44.
    0x184800: 0xe58654e0,  # Waiting watchdog state, separate from core state.
    0x187be8: 0xe152000a,  # Running compares reported vs active cookie.
    0x1741ac: 0xe1a01004,  # Wrapper forwards cookie to queued controller event.
}
DIO_SITES = {
    0x1655c0: 0xe5950224,  # CSIService's watchdog wrapper.
    0x164b84: 0xe1c45cb0,  # Wrapper saves the request cookie at +0xc0.
    0x165544: 0xe3a01000,  # Aggregate local watchdog query.
    0x1648a8: 0xe1d31cf0,  # updateWatchdogState reads the saved cookie.
    0x1648c4: 0xe5933008,  # Peer callback virtual slot +8.
}
SI_CALLS = {0x1847f0: 0x17445c, 0x1741b4: 0x12dbdc}
DIO_CALLS = {0x1655d0: 0x164b58, 0x16554c: 0x1180d4}


def check(image, sites, calls):
    for address, expected in sites.items():
        if image.word(address) != expected:
            raise ValueError('Instruction gate mismatch at %#x' % address)
    for address, expected in calls.items():
        if image.arm_bl_target(address) != expected:
            raise ValueError('Call gate mismatch at %#x' % address)


def emulate(si, dio):
    # Actual ARM executes; log threshold, peer interfaces and enqueue are mocks.
    from tools.firmware.emulate_p5092_si_manager import (
        Machine, MEMORY, OBJECT, EVENT, VTABLE, EXECUTE, CATEGORY, GOT, STACK,
        running_watchdog_cookie_case,
    )
    result = {}
    names = {}
    for value in range(5):
        m = Machine(si)
        m.run(0x173ed8, value)
        address = m.u.reg_read(m.regs[0])
        names[value] = bytes(m.u.mem_read(address, 100)).split(b'\0')[0].decode('ascii')
    assert names == {0: 'UNKNOWN', 1: 'OK', 2: 'NOK', 3: 'NONE', 4: 'DECODER_NOK'}
    result['si_watchdog_names'] = names
    result['running_cookie_cases'] = [running_watchdog_cookie_case(si, value)
                                      for value in (0, 1, 2, 4)]

    m = Machine(si)
    wrapper, registry, iface, peer = OBJECT, EVENT, MEMORY + 0x8000, MEMORY + 0x6000
    m.put(wrapper + 4, peer)
    m.put(peer + 4, registry)
    m.put(registry + 4, 0)
    m.put(registry + 0x12 * 4, iface)
    m.put(iface, VTABLE)
    m.put(VTABLE + 0xc, EXECUTE)
    m.put(GOT + 0xc30, CATEGORY)
    m.put(CATEGORY + 0x38, 100)
    requests = []

    def request():
        target, cookie, unused, ignored = m.args()
        assert target == iface and cookie == 7
        requests.append(cookie)
        m.ret()

    m.calls[EXECUTE] = request
    m.run(0x17445c, wrapper, 7)
    assert requests == [7]
    result['si_peer_requests'] = requests

    for cookie in (7, 32767, -32768):
        m = Machine(dio)
        service, wrapper = OBJECT, EVENT
        m.put(0x1a5dc0 + 0xce4, CATEGORY)
        m.put(CATEGORY + 0x38, 100)  # Skip only diagnostic formatting.
        m.put(service + 0x224, wrapper)
        calls = []

        def query():
            target, module, low, high = m.args()
            assert target == wrapper + 0xa8 and module == 0 and low == high == 0
            calls.append('aggregate_local_watchdog_query')
            m.ret()

        m.calls[0x1180d4] = query
        m.run(0x165594, service, cookie)
        saved = int.from_bytes(m.u.mem_read(wrapper + 0xc0, 2), 'little', signed=True)
        assert saved == cookie and calls == ['aggregate_local_watchdog_query']
        result.setdefault('dio_requests', []).append({'cookie': cookie, 'saved_cookie': saved})

    m = Machine(dio)
    service, wrapper, peer, registry, iface = OBJECT, EVENT, MEMORY + 0x6000, MEMORY + 0x7000, MEMORY + 0x8000
    m.put(0x1a5dc0 + 0xce4, CATEGORY)
    m.put(CATEGORY + 0x38, 100)
    m.put(service + 0x224, wrapper)
    m.put(wrapper + 0xc0, 7)
    m.put(service + 0x218, peer)
    m.put(peer, VTABLE)
    m.put(VTABLE + 8, EXECUTE)
    m.put(peer + 4, registry)
    m.put(registry + 4, 0)
    m.put(registry + 0x12 * 4, iface)
    m.put(iface, VTABLE + 0x40)
    m.put(VTABLE + 0x48, EXECUTE + 4)
    reports = []

    def alive():
        m.ret(1)

    def report():
        target, cookie, state, unused = m.args()
        assert target == iface and cookie == 7 and state == 1
        reports.append({'cookie': cookie, 'state': state})
        m.ret()

    m.calls[EXECUTE] = alive
    m.calls[EXECUTE + 4] = report
    m.run(0x164820, service, 1)
    assert reports == [{'cookie': 7, 'state': 1}]
    result['dio_peer_reports'] = reports
    aggregate = []
    for monitor_state, expected in ((1, 3), (2, 1), (3, 2), (4, 0)):
        def aggregate_report():
            target, cookie, state, unused = m.args()
            assert target == iface and cookie == 7 and state == expected
            aggregate.append({'monitor_state': monitor_state, 'si_state': state})
            m.ret()

        m.calls[EXECUTE + 4] = aggregate_report
        m.put(STACK, monitor_state)
        m.run(0x164d44, service, 0, 0, 0)
    assert len(aggregate) == 4
    result['dio_aggregate_state_conversion'] = aggregate
    result['scope'] = 'Saved ARM decisions; peer dispatch, logs and watchdog job enqueue mocked'
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('si', type=Path)
    parser.add_argument('dio', type=Path)
    parser.add_argument('--emulate', action='store_true')
    parser.add_argument('--output', type=Path)
    args = parser.parse_args()
    si = SavedELF(args.si, SI_HASH)
    dio = SavedELF(args.dio, FILES['dio'][1])
    check(si, SI_SITES, SI_CALLS)
    check(dio, DIO_SITES, DIO_CALLS)
    result = {'si_sha256': si.sha256, 'dio_sha256': dio.sha256,
              'scope': 'Static instruction and call gates; no live IPC or deployment validation',
              'si_request': '0x1846e0 -> 0x17445c provideWatchdogState(cookie)',
              'dio_request': '0x165594 stores cookie then queries aggregate local watchdog',
              'dio_reply': '0x164820 updateWatchdogState(cookie, state)',
              'si_reply': '0x17414c -> 0x12dbdc queued controller watchdog event'}
    if args.emulate:
        result['arm_execution'] = emulate(si, dio)
    text = json.dumps(result, indent=2) + '\n'
    if args.output:
        args.output.write_text(text)
    else:
        print(text, end='')


if __name__ == '__main__':
    main()
