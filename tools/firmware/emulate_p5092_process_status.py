"""Execute pinned ProcessTNG ExitState producer with mocked mutex/condition ops.

No HU. Native code constructs the callback bytes and saves its last child PID.
The caller supplies the same flag/value obtained by the native waitid monitor.
"""
from pathlib import Path
import struct

from tools.firmware.inspect_p5092_loader import OSAL, plt_import
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.emulate_p5092_si_manager import Machine, OBJECT, EXECUTE


def verify(path):
    elf = SavedELF(Path(path), OSAL)
    machine = Machine(elf)
    # Independent instruction checks at the waitid -> callback boundary.
    expected = {0x4ffec: 0xe59d8014, 0x4fff0: 0xe59d401c, 0x4fff4: 0xe59da024,
                0x4fffc: 0xe2588001, 0x50000: 0x13a08001,
                0x500bc: 0xe1a01008, 0x500c0: 0xe1a0200a,
                0x24104: 0xe5cd1005, 0x24108: 0xe58d2008,
                0x2410c: 0xe58d400c, 0x24110: 0xe5cd3004,
                0x2413c: 0xe584c00c, 0x24144: 0xe584c008}
    for address, word in expected.items():
        assert elf.word(address) == word, hex(address)
    assert plt_import(elf, elf.arm_bl_target(0x4ffe4)) == 'waitid'
    assert elf.arm_bl_target(0x500c8) == 0x240ec
    for address in (0x1b6fc, 0x1bc48, 0x1c470):
        machine.calls[address] = lambda: machine.ret(0)
    process, listener, vtable = OBJECT, OBJECT + 0x200, OBJECT + 0x300
    observations = []
    def callback():
        self, status, _, _ = machine.args()
        assert self == listener
        raw = bytes(machine.u.mem_read(status, 12))
        exited, signaled = raw[:2]
        value, owner = struct.unpack_from('<iI', raw, 4)
        assert owner == process and machine.get(process + 8) == 0xffffffff
        observations.append({'exited': exited, 'signaled': signaled, 'value': value,
                             'pid': machine.get(process + 12)})
        machine.ret()
    machine.calls[EXECUTE] = callback
    machine.put(listener, vtable)
    machine.put(vtable + 8, EXECUTE)
    machine.put(process + 0x68, listener)
    for signaled, value in ((0, 0), (0, 23), (1, 11), (1, 15)):
        machine.put(process + 8, 2146431)
        machine.run(0x240ec, process, signaled, value)
        assert observations[-1] == {'exited': 1, 'signaled': signaled,
                                     'value': value, 'pid': 2146431}
    return {'osal_sha256': elf.sha256, 'callback_bytes': 12,
            'status_value_offset': 4, 'process_pointer_offset': 8,
            'last_pid_offset': 12, 'cases': observations,
            'scope': 'Actual saved ExitState producer; waitid outcome supplied, mutex/condition and callback consumer mocked'}
