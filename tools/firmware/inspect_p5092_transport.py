#!/usr/bin/env python3
"""Read-only, hash-pinned extraction of P5092 transport error conversions.

Runs on the host with Python stdlib; never loads or executes firmware code.
Input: verified libNmeBaseClasses.so. Output: JSON to stdout.
"""

import argparse
import hashlib
import json
from pathlib import Path
import struct


EXPECTED_SHA256 = "d69b568cc93759d44c7ac9dfd94d069ee52d7fc28829e9feb1086627d244505b"


def inspect(path):
    raw = path.read_bytes()
    digest = hashlib.sha256(raw).hexdigest()
    if digest != EXPECTED_SHA256:
        raise ValueError("Unsupported firmware SHA-256; refusing fixed-address analysis")
    if raw[:7] != b"\x7fELF\x01\x01\x01":
        raise ValueError("Expected little-endian ELF32")
    phoff = struct.unpack_from("<I", raw, 28)[0]
    phsize, phcount = struct.unpack_from("<HH", raw, 42)
    segments = []
    for index in range(phcount):
        kind, offset, va, _, size, _, _, _ = struct.unpack_from(
            "<8I", raw, phoff + index * phsize)
        if kind == 1:
            segments.append((va, offset, size))

    def read(va, size):
        for start, offset, length in segments:
            if start <= va and va + size <= start + length:
                return raw[offset + va - start:offset + va - start + size]
        raise ValueError("Unmapped ELF address: %#x" % va)

    def word(va):
        return struct.unpack("<I", read(va, 4))[0]

    def branch(va):
        instruction = word(va)
        if instruction >> 24 != 0xEA:
            raise ValueError("Expected unconditional ARM B at %#x" % va)
        displacement = instruction & 0xFFFFFF
        if displacement & 0x800000:
            displacement -= 0x1000000
        return va + 8 + displacement * 4

    result = []
    for transport_error in range(-12, 1):
        target = branch(0x1888D0 + (transport_error + 12) * 4)
        instruction = word(target)
        # All selected cases use MOV r0, #imm8 (no rotation).
        if instruction & 0xFFFFFF00 != 0xE3A00000:
            raise ValueError("Unexpected error conversion at %#x" % target)
        cinemo_error = instruction & 0xFF
        string_case = branch(0x93880 + cinemo_error * 4)
        instruction = word(string_case)
        if instruction & 0xFFFFF000 != 0xE59F0000:
            raise ValueError("Expected LDR r0, [pc, #imm] at %#x" % string_case)
        relative = word(string_case + 8 + (instruction & 0xFFF))
        if word(string_case + 4) != 0xE0830000:
            raise ValueError("Expected ADD r0, r3, r0")
        string_va = (0x258110 + relative) & 0xFFFFFFFF
        name = read(string_va, 96).split(b"\0", 1)[0].decode("ascii")
        result.append({"transport_return": transport_error,
                       "cinemo_status": cinemo_error, "name": name})
    return {"sha256": digest, "elf_executed": False,
            "conversion_va": "0x1888b0", "errors": result}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("library", type=Path, help="P5092 libNmeBaseClasses.so")
    args = parser.parse_args()
    try:
        result = inspect(args.library)
    except (OSError, ValueError, struct.error) as exc:
        parser.exit(1, "%s\n" % exc)
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    main()
