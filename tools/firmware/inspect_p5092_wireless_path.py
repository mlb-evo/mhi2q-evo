#!/usr/bin/env python3
"""Inspect saved P5092 ELF files on the host; no firmware execution or HU access.

Extracts callback slots, transport defaults and option keys. Interprets only
the small ID comparison tree in dio's ReadIAP2 consumer, after frame validation.
This is not a whole-program or runtime proof of absent wireless support.
"""

import argparse
import hashlib
import json
from pathlib import Path
import struct


FILES = {
    "vfs": ("mnt/app/armle/usr/lib/cinemo/libNmeVfs.so",
            "7cb704189842a03e07cc1360813eda0e9175150df85facc65d6bac5427726fad"),
    "sdk": ("mnt/app/armle/usr/lib/libNmeSDK.so",
            "a34a968e10b5193d9bd8ee80abd89d29e987d1b573a72f44d85865fd11ace73e"),
    "base": ("mnt/app/armle/usr/lib/libNmeBaseClasses.so",
             "d69b568cc93759d44c7ac9dfd94d069ee52d7fc28829e9feb1086627d244505b"),
    "dio": ("eso/bin/apps/dio_manager",
            "a75b00633afd15ca55ceacbcc4ecc105c1c3f46bd2f54db07c81cec1f8160b1d"),
}
WIRELESS_IDS = (0x4300, 0x4301, 0x4E0D, 0x4E0E, 0x5702, 0x5703)


class SavedELF:
    def __init__(self, path, expected_hash):
        self.raw = path.read_bytes()
        self.sha256 = hashlib.sha256(self.raw).hexdigest()
        if self.sha256 != expected_hash:
            raise ValueError("Unsupported firmware SHA-256: %s" % path.name)
        phoff = struct.unpack_from("<I", self.raw, 28)[0]
        phsize, phcount = struct.unpack_from("<HH", self.raw, 42)
        self.segments = []
        for index in range(phcount):
            kind, offset, va, _, size, _, _, _ = struct.unpack_from(
                "<8I", self.raw, phoff + index * phsize)
            if kind == 1:
                self.segments.append((va, offset, size))

    def read(self, va, count):
        for start, offset, size in self.segments:
            if start <= va and va + count <= start + size:
                return self.raw[offset + va - start:offset + va - start + count]
        raise ValueError("Unmapped address: %#x" % va)

    def word(self, va):
        return struct.unpack("<I", self.read(va, 4))[0]

    def arm_bl_target(self, va):
        instruction = self.word(va)
        if instruction & 0xFF000000 != 0xEB000000:
            raise ValueError("Expected unconditional ARM BL at %#x" % va)
        displacement = instruction & 0xFFFFFF
        if displacement & 0x800000:
            displacement -= 0x1000000
        return va + 8 + displacement * 4

    def string(self, va):
        result = bytearray()
        for offset in range(256):
            byte = self.read(va + offset, 1)
            if byte == b"\0":
                return result.decode("ascii")
            result.extend(byte)
        raise ValueError("Unterminated string at %#x" % va)


def consumer_route(dio, message_id):
    pc, r3, equal = 0x17F578, None, False
    boundaries = {0x17F4FC: "generic_logging_then_read_loop",
                  0x17F79C: "handler_4e0a", 0x17F7D4: "handler_5001",
                  0x17F5A0: "handler_4e09"}
    route = []
    for _ in range(16):
        route.append(hex(pc))
        if pc in boundaries:
            return {"message_id": hex(message_id), "outcome": boundaries[pc],
                    "boundary_va": hex(pc), "route": route}
        instruction = dio.word(pc)
        if instruction & 0xFFF0F000 == 0xE3003000:  # MOVW r3, imm16
            r3 = ((instruction >> 4) & 0xF000) | (instruction & 0xFFF)
        elif instruction == 0xE1500003:  # CMP r0, r3; r0 is message ID
            if r3 is None:
                raise ValueError("Unknown comparison operand")
            equal = message_id == r3
        elif instruction == 0xE1A0A000:  # MOV sl, r0; no effect on flags
            pass
        elif instruction & 0x0F000000 == 0x0A000000:  # B, never BL
            condition = instruction >> 28
            if condition not in (0, 1):
                raise ValueError("Unsupported branch condition")
            if equal == (condition == 0):
                displacement = instruction & 0xFFFFFF
                if displacement & 0x800000:
                    displacement -= 0x1000000
                pc += 8 + displacement * 4
                continue
        else:
            raise ValueError("Unsupported instruction at %#x" % pc)
        pc += 4
    raise ValueError("Consumer comparison step limit exceeded")


def inspect(root):
    images = {name: SavedELF(root / path, digest)
              for name, (path, digest) in FILES.items()}
    vfs, sdk, base, dio = (images[name] for name in ("vfs", "sdk", "base", "dio"))
    slots = {
        "NmeIAP2Device_raw_callback": (vfs, 0x21D758),
        "NmeIAPDevice_fanout_thunk": (vfs, 0x21DE5C),
        "NmeVfsIAPPassthru_enqueue_thunk": (vfs, 0x21EE80),
        "NmeVfsIAPPassthru_dequeue_thunk": (vfs, 0x21EE68),
        "ICinemoIAP_ReadIAP2": (sdk, 0xB3248),
        "ICinemoIAP_Open": (sdk, 0xB321C),
    }
    return {
        "sha256": {name: elf.sha256 for name, elf in images.items()},
        "elf_executed": False,
        "scope": "selected static slots, strings and validated-frame consumer ID tree",
        "slots": {name: {"slot_va": hex(va), "target_va": hex(elf.word(va))}
                  for name, (elf, va) in slots.items()},
        "option_keys": {"T_IAP_TRANSPORT_LIBRARIES": base.string(base.word(0x24E860)),
                        "T_IAP_TRANSPORT_OPTION_STRING": base.string(base.word(0x24E864))},
        "reset_transport_factories": [base.string(0x1E6B00), base.string(0x1E6B28)],
        "sdk_open_outer_schemes": [sdk.string(0xADD18), sdk.string(0xADD1C)],
        "transport_factory_call": {
            "call_va": "0x12b490", "plt_target_va": hex(vfs.arm_bl_target(0x12B490)),
            "symbol": "_ZN19NmeTransportFactory15CreateTransportEPKcS1_RK11INmeOptionsRP12NmeTransport",
            "abi": ["r0: factory this", "r1: URL", "r2: extra options string",
                    "r3: const INmeOptions reference", "stack[0]: output reference"],
        },
        "consumer_routes": [consumer_route(dio, value)
                            for value in (*WIRELESS_IDS, 0x4E09, 0x4E0A, 0x5001)],
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("files_root", type=Path, help="collected visit/files directory")
    args = parser.parse_args()
    try:
        result = inspect(args.files_root)
    except (OSError, ValueError, struct.error) as exc:
        parser.exit(1, "%s\n" % exc)
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    main()
