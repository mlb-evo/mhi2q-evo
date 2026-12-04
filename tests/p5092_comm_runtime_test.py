#!/usr/bin/env python3
"""Literal differential vectors against saved P5092 ARM scalar writers."""
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from tools.firmware.inspect_p5092_comm_runtime import (
    COMM_HASH, IPL_HASH, DynamicELF, handoff_argument_bytes, inspect, primitive_bytes, native_uuid_bytes, native_start_failure_event, native_error_metadata, native_pending_dynamic_start, native_start_status, inspect_provider_missing_json)
from tools.firmware.emulate_p5092_bt_handoff_proxy import PROXY_HASH
from tools.firmware.inspect_p5092_wireless_path import SavedELF


def main():
    if len(sys.argv) != 2:
        raise SystemExit('usage: p5092_comm_runtime_test.py LIBRARY_DIRECTORY')
    folder = Path(sys.argv[1])
    report = inspect(folder)
    assert report['runtime_adapter_implemented'] is True
    assert report['runtime_adapter_on_unit_verified'] is False
    elf = SavedELF(folder / 'libcomm.so', COMM_HASH)
    assert native_pending_dynamic_start(elf) == 0
    assert native_start_status(elf, 0, 0) == 1
    assert native_start_status(elf, 0, 9) == 1
    assert native_start_status(elf, 1, 1) == 0
    assert elf.string(0xc44c8) == "FW_COMM_DumpModel"
    from tools.firmware.inspect_p5092_loader import UTIL
    assert inspect_provider_missing_json(SavedELF(folder / 'libutil.so', UTIL)) == {
        'source': 'Provider.cxx', 'line': 210, 'kind': 'json_file_missing'}
    # Real saved ARM callback writes failed event/detail as independent literals.
    assert native_start_failure_event(elf) == (1, 1)
    assert report['initialization_diagnostics']['error_storage_bytes'] == 2328
    dynamic = DynamicELF(elf)
    # The vtable's imported writer entries must resolve through dynamic REL,
    # despite absent section headers and zero values in the saved slot itself.
    assert dynamic.relocated_word(0xc5a44) == 0x3c7b4
    assert dynamic.relocated_word(0xc5a58) == 0x3bd34
    assert dynamic.relocated_word(0xc5a50) == 0x3ca34
    try:
        dynamic.relocated_word(0xc5b38)
    except ValueError as error:
        assert '__cxa_pure_virtual' in str(error)
    else:
        raise AssertionError('Undefined external must not resolve to address zero')
    vectors = [('bool', 0, '00'), ('bool', 1, 'ff'), ('bool', 7, 'ff'),
               ('u16', 17, '0011'), ('u16', 0x1234, '1234'),
               ('u16', 0xffff, 'ffff'), ('u32', 0, '00000000'),
               ('u32', 2, '00000002'), ('u32', 0x12345678, '12345678'),
               ('u32', 0xffffffff, 'ffffffff')]
    vectors += [('ascii_string', '', '000000'),
                ('ascii_string', 'A', '00000141'),
                ('ascii_string', '02:00:00:00:00:01',
                 '00001130323a30303a30303a30303a30303a3031')]
    for kind, value, expected in vectors:
        actual = primitive_bytes(elf, kind, value)
        assert actual.hex() == expected, (kind, value, actual.hex())
    ipl = SavedELF(folder / 'libiplcommon.so', IPL_HASH)
    assert native_error_metadata(ipl) == (0x5002000, 210)
    assert report['initialization_diagnostics']['error_file_offset'] == 8
    assert report['initialization_diagnostics']['error_line_offset'] == 12
    # Independent literal native layout: state/padding, LE fields, six tail bytes.
    for value, expected in [
        ('abec271c-8352-4a6b-a4a5-a36dfd6f8f02', '000000001c27ecab52836b4aa5a4a36dfd6f8f02'),
        ('63fedff0-a108-5360-bab1-6cc1456a6d8f', '00000000f0dffe6308a16053b1ba6cc1456a6d8f'),
        ('e89f426d-df36-46c9-b54d-712527c0309a', '000000006d429fe836dfc9464db5712527c0309a'),
        ('fa60e661-b204-58e6-937d-484b8a10b0e4', '0000000061e660fa04b2e6587d93484b8a10b0e4')]:
        assert native_uuid_bytes(ipl, value).hex() == expected
    proxy = SavedELF(folder / 'factories/libasimmxconnectivity_bluetoothproxy.so', PROXY_HASH)
    payloads = [(2, ['02:00:00:00:00:01'],
                 '0000000200000000010000001130323a30303a30303a30303a30303a3031'),
                (0, [], '000000000000000000'),
                (2, None, '00000002ff')]
    for mode, addresses, expected in payloads:
        actual = handoff_argument_bytes(elf, proxy, mode, addresses)
        assert actual.hex() == expected, actual.hex()
    print('P5092 COMM: relocations, thirteen ARM primitive, four UUID and three argument vectors passed')


if __name__ == '__main__':
    main()
