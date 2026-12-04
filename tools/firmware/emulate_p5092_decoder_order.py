#!/usr/bin/env python3
"""Execute stock P5092 decoder-order configuration with synthetic OMX callbacks.

Host only; no head-unit access and no proprietary decoder execution. Verifies
the extension name, parameter ABI, preserved driver fields and failure flow.
"""
import argparse
import json
from pathlib import Path
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.emulate_p5092_si_manager import Machine, OBJECT, EXECUTE

SHA256 = "01c116b1674215daa0602d556a6d9b2eb48c2113ca294ea1f5d58787e3f656f2"


def verify(path):
    elf = SavedELF(path, SHA256)
    assert elf.word(0x8A020) == 0xE3A01001  # configure: enabled=true
    assert elf.arm_bl_target(0x8A04C) == 0x1A89C  # enableDecoderOrderMode PLT
    for failure in range(4):
        m = Machine(elf)
        handle, category = OBJECT + 0x100, OBJECT + 0x200
        m.put(OBJECT + 4, handle)
        for offset, callback in ((0x28, EXECUTE), (0x18, EXECUTE + 4),
                                 (0x1C, EXECUTE + 8)):
            m.put(handle + offset, callback)
        # Disable stock error logging; its logger is outside this experiment.
        m.put(0xB8D40 + 0x1230, category)
        m.put(category, 100)
        observed = []

        def zero():
            dest, value, size, _ = m.args()
            assert value == 0
            m.u.mem_write(dest, bytes(size))
            m.ret(dest)

        def extension():
            h, name, out, _ = m.args()
            assert h == handle
            assert bytes(m.u.mem_read(name, 100)).split(b'\0')[0] == (
                b"OMX.QCOM.index.config.video.DisplayPictureBuffer")
            observed.append("extension")
            m.put(out, 0x7F001234)
            m.ret(0x8000101A if failure == 1 else 0)

        def get():
            h, index, data, _ = m.args()
            assert h == handle and index == 0x7F001234
            assert struct.unpack('<5I', m.u.mem_read(data, 20)) == (20, 0x101, 0, 0, 0)
            observed.append("get")
            m.put(data + 8, 1)
            m.ret(0x80001001 if failure == 2 else 0)

        def set_parameter():
            h, index, data, _ = m.args()
            assert h == handle and index == 0x7F001234
            assert struct.unpack('<5I', m.u.mem_read(data, 20)) == (20, 0x101, 1, 1, 1)
            observed.append("set")
            m.ret(0x80001001 if failure == 3 else 0)

        m.calls.update({0x1A944: zero, EXECUTE: extension,
                        EXECUTE + 4: get, EXECUTE + 8: set_parameter})
        result = m.run(0x86EA8, OBJECT, 1)
        assert bool(result) == bool(failure)
        assert observed == ["extension", "get", "set"][:failure or 3]
    return {"sha256": elf.sha256, "stock_configure_enables_decode_order": True,
            "parameter_abi_and_preserved_port": "passed", "failure_stages": 3,
            "mocked": ["OMX callbacks", "memset", "logging disabled"],
            "hardware_decoding_verified": False, "hu_access": "none"}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("libairplay", type=Path)
    args = parser.parse_args()
    print(json.dumps(verify(args.libairplay), indent=2))
