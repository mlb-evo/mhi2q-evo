#!/usr/bin/env python3
"""Prepare a complete pinned BT host with one callback bound by LD_PRELOAD.

Only the dynamic callback symbol becomes an undefined import. The native thunk,
instructions, layout, permissions and original firmware file stay unchanged.
"""
import argparse
from pathlib import Path
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from tools.firmware.inspect_p5092_comm_runtime import DynamicELF, DT_SYMTAB

BT_SHA = 'bd0068b7323859637154d7d1badeadcd388bafd9e1011cfe640cd7b19cf43255'
CALLBACK = '_ZN7btstack17BluetoothServices26BtHandlerCallbackmeHandler8callbackEPK8_BtEvent'
CALLBACK_ADDRESS = 0x12b9a0
CALLBACK_SLOT = 0x2c125c
R_ARM_GLOB_DAT = 21
ELF_SYMBOL_BYTES = 16


def prepare(raw):
    # Shared reader validates the complete source hash, not selected code only.
    import hashlib
    if hashlib.sha256(raw).hexdigest() != BT_SHA:
        raise ValueError('Unsupported stock btstack hash')
    # SavedELF intentionally reads files; use the same dynamic parser on a
    # byte-backed view with identical bounds/string semantics.
    class Image:
        def __init__(self):
            self.raw = raw
        def read(self, address, size):
            phoff = struct.unpack_from('<I', raw, 28)[0]
            step, count = struct.unpack_from('<HH', raw, 42)
            for i in range(count):
                kind, offset, va, _, length = struct.unpack_from('<5I', raw, phoff + step * i)
                if kind == 1 and va <= address and address + size <= va + length:
                    return raw[offset + address - va:offset + address - va + size]
            raise ValueError('Unmapped BT address')
        def word(self, address):
            return struct.unpack('<I', self.read(address, 4))[0]
        def string(self, address):
            result = bytearray()
            while len(result) < 4096:
                value = self.read(address + len(result), 1)
                if value == b'\0':
                    return result.decode()
                result.extend(value)
            raise ValueError('Unterminated BT string')
    image = Image()
    dynamic = DynamicELF(image)
    symbol = dynamic.symbol(CALLBACK)
    index = dynamic.symbols.index(symbol)
    if (symbol['value'], symbol['size'], dynamic.relocations[CALLBACK_SLOT]) != (
            CALLBACK_ADDRESS, 16, (R_ARM_GLOB_DAT, index)):
        raise ValueError('Unsupported BT callback binding')
    address = dynamic.tags[DT_SYMTAB] + index * ELF_SYMBOL_BYTES
    # The pinned dynsym is in the offset-zero PT_LOAD mapping.
    offset = address - 0x100000
    if raw[offset:offset + ELF_SYMBOL_BYTES] != image.read(address, ELF_SYMBOL_BYTES):
        raise ValueError('Unsupported BT dynsym mapping')
    output = bytearray(raw)
    struct.pack_into('<II', output, offset + 4, 0, 0)  # st_value, st_size
    struct.pack_into('<H', output, offset + 14, 0)      # SHN_UNDEF
    return bytes(output)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('original', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    args.output.write_bytes(prepare(args.original.read_bytes()))
