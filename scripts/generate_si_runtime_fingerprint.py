#!/usr/bin/env python3
"""Gate all executable bytes of pinned local SI/UTIL/COMM before interception."""
import argparse
from pathlib import Path
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from tools.firmware.inspect_p5092_si_context import SI_HASH
from tools.firmware.inspect_p5092_loader import UTIL
from tools.firmware.inspect_p5092_comm_runtime import COMM_HASH, DynamicELF
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from scripts.prepare_si_hook_host import prepare

ANCHORS = (
    ("si", SI_HASH, "_ZN10smartphone31CSmartphoneIntegratorController11s_pInstanceE", 0x1c5910),
    ("util", UTIL, "_ZN4util9MD5EngineC1Ev", None),
    ("comm", COMM_HASH,
     "_ZN4comm12ActiveObject5enqueERKN4util9SharedPtrINS_17ActiveObjectEventENS1_20SharedPtrDefaultBaseEEEb",
     None),
)


def generate(paths):
    out = ["/* Generated from pinned local ELF files; do not edit or commit. */"]
    checks = []
    for path, (name, sha, anchor, fixed) in zip(paths, ANCHORS):
        elf = SavedELF(path, sha)
        dynamic = DynamicELF(elf)
        symbol = dynamic.symbol(anchor)
        if fixed is not None and symbol["value"] != fixed:
            raise ValueError("Unexpected SI anchor")
        phoff = struct.unpack_from("<I", elf.raw, 28)[0]
        phsize, phcount = struct.unpack_from("<HH", elf.raw, 42)
        for i in range(phcount):
            kind, offset, address, _, size, _, flags, _ = struct.unpack_from(
                "<8I", elf.raw, phoff + i * phsize)
            if kind != 1 or not flags & 1:
                continue
            if any(address <= r < address + size for r in dynamic.relocations):
                raise ValueError("Cannot compare relocated executable bytes")
            image = prepare(elf.raw) if name == "si" else elf.raw
            data = image[offset:offset + size]
            array = "si_runtime_%s_%d" % (name, i)
            out.append("static const unsigned char %s[] = {" % array)
            out.extend("    " + ", ".join("0x%02x" % b for b in data[j:j + 16]) + ","
                       for j in range(0, len(data), 16))
            out.append("};")
            checks.append('    {%d, "%s", 0x%xu, 0x%xu, %s, sizeof(%s)},' %
                          (0 if name == "si" else 1 if name == "util" else 2,
                           anchor, symbol["value"], address, array, array))
    out.append("static const struct { unsigned library; const char *symbol; uintptr_t anchor, offset; const unsigned char *bytes; size_t size; }")
    out.append("si_runtime_checks[] = {")
    out.extend(checks)
    out.append("};")
    return "\n".join(out) + "\n"


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("si", type=Path)
    parser.add_argument("util", type=Path)
    parser.add_argument("comm", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    args.output.write_text(generate((args.si, args.util, args.comm)))
