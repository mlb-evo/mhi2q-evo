#!/usr/bin/env python3
"""Trace only the comparison tree in P5092 IAP OnControl, without executing ELF.

Host-only Python stdlib. Requires the exact collected libNmeVfs.so hash.
Starts after the raw-message callback; does not model that callback or handlers.
"""

import argparse
import hashlib
import json
from pathlib import Path
import struct


EXPECTED_SHA256 = "7cb704189842a03e07cc1360813eda0e9175150df85facc65d6bac5427726fad"
MESSAGE_IDS = (0x1D00, 0x4300, 0x4301, 0x4E0D, 0x4E0E, 0x5702, 0x5703,
               0x00B0, 0x00B1, 0x00B2, 0x00B3, 0x00B4,
               0x0B00, 0x0B01, 0x0B02, 0x0B03)


def inspect(path):
    raw = path.read_bytes()
    digest = hashlib.sha256(raw).hexdigest()
    if digest != EXPECTED_SHA256:
        raise ValueError("Unsupported firmware SHA-256")
    phoff = struct.unpack_from("<I", raw, 28)[0]
    phsize, phcount = struct.unpack_from("<HH", raw, 42)
    segments = []
    for index in range(phcount):
        kind, offset, va, _, size, _, _, _ = struct.unpack_from(
            "<8I", raw, phoff + index * phsize)
        if kind == 1:
            segments.append((va, offset, size))

    def word(va):
        for start, offset, size in segments:
            if start <= va and va + 4 <= start + size:
                return struct.unpack_from("<I", raw, offset + va - start)[0]
        raise ValueError("Unmapped address: %#x" % va)

    traces = []
    for message_id in MESSAGE_IDS:
        pc, r2, zero, carry = 0xE49D4, None, False, False
        route = []
        for _ in range(64):
            route.append(hex(pc))
            if pc == 0xE4A18:
                outcome = "generic_log_and_cleanup"
                break
            instruction = word(pc)
            if instruction & 0xFFF0F000 == 0xE3002000:  # MOVW r2, imm16
                r2 = ((instruction >> 4) & 0xF000) | (instruction & 0xFFF)
            elif instruction == 0xE1530002:  # CMP r3, r2
                if r2 is None:
                    raise ValueError("CMP with unknown r2")
                zero, carry = message_id == r2, message_id >= r2
            elif instruction & 0xFFFFF000 == 0xE3530000:  # CMP r3, imm
                imm, rotate = instruction & 0xFF, ((instruction >> 8) & 15) * 2
                value = ((imm >> rotate) | (imm << ((32 - rotate) % 32))) & 0xFFFFFFFF
                zero, carry = message_id == value, message_id >= value
            elif instruction & 0x0F000000 == 0x0A000000:  # B, never BL
                condition = instruction >> 28
                conditions = {0: zero, 1: not zero, 2: carry, 3: not carry,
                              8: carry and not zero, 9: not carry or zero, 14: True}
                if condition not in conditions:
                    raise ValueError("Unsupported branch condition")
                if conditions[condition]:
                    displacement = instruction & 0xFFFFFF
                    if displacement & 0x800000:
                        displacement -= 0x1000000
                    pc += 8 + displacement * 4
                    continue
            else:
                # Stop before executing a handler, call, memory access or other operation.
                outcome = "handler_boundary"
                break
            pc += 4
        else:
            raise ValueError("Comparison-tree step limit exceeded")
        traces.append({"message_id": hex(message_id), "outcome": outcome,
                       "boundary_va": hex(pc), "route": route})
    return {"sha256": digest, "scope": "post-callback comparison tree only",
            "elf_executed": False, "traces": traces}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("library", type=Path)
    args = parser.parse_args()
    try:
        result = inspect(args.library)
    except (OSError, ValueError, struct.error) as exc:
        parser.exit(1, "%s\n" % exc)
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    main()
