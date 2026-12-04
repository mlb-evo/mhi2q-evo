#!/usr/bin/env python3
"""Prepare a full pinned SI copy with loader-declared writable executable text.

Only the PF_W bit of its RX PT_LOAD changes. Instructions/addresses/sections
are unchanged. Loader behavior remains a manual HU validation requirement.
"""
import argparse
import hashlib
from pathlib import Path
import struct

SI_SHA = 'ac614c59f9b022b55151f2fef7983dca65631a2223830aa8ac83199305069239'
ELF_PT_LOAD = 1
ELF_PF_EXECUTE = 1
ELF_PF_WRITE = 2
ELF_PF_READ = 4
ELF_PH_FLAGS_OFFSET = 24
ELF_PH_BYTES = 32
SI_TEXT_ADDRESS = 0x100000
SI_TEXT_BYTES = 0xbca0c


def prepare(raw):
    if hashlib.sha256(raw).hexdigest() != SI_SHA:
        raise ValueError('Unsupported stock SI hash')
    phoff = struct.unpack_from('<I', raw, 28)[0]
    step, count = struct.unpack_from('<HH', raw, 42)
    if step != ELF_PH_BYTES:
        raise ValueError('Unsupported program headers')
    matches = []
    for i in range(count):
        at = phoff + i * step
        kind, offset, address, _, size, mem_size, flags, _ = struct.unpack_from('<8I', raw, at)
        if kind == ELF_PT_LOAD and flags & ELF_PF_EXECUTE:
            if (offset, address, size, mem_size, flags) != (0, SI_TEXT_ADDRESS, SI_TEXT_BYTES,
                                                          SI_TEXT_BYTES, ELF_PF_READ | ELF_PF_EXECUTE):
                raise ValueError('Unsupported executable load segment')
            matches.append(at + ELF_PH_FLAGS_OFFSET)
    if len(matches) != 1:
        raise ValueError('Expected one executable segment')
    prepared = bytearray(raw)
    struct.pack_into('<I', prepared, matches[0], ELF_PF_READ | ELF_PF_WRITE | ELF_PF_EXECUTE)
    return bytes(prepared)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('original', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    data = prepare(args.original.read_bytes())
    args.output.write_bytes(data)
    print('Prepared complete SI hook host; original unchanged; SHA-256=' + hashlib.sha256(data).hexdigest())
