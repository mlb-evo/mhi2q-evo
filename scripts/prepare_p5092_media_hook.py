"""Generate read-only memory gates for the one saved P5092 Media image."""
import argparse
import hashlib
from pathlib import Path
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from tools.firmware.inspect_p5092_fileplayer_seek import inspect, MEDIA_SHA256
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.inspect_p5092_comm_runtime import DynamicELF
from tools.firmware.inspect_p5092_loader import plt_import


def prepare(path):
    inspect(path)
    elf = SavedELF(path, MEDIA_SHA256)
    dynamic = DynamicELF(elf)
    imports = {
        0x15f400: '_ZN14CITypesFactory12createStringEPKcN4util20UnicodeString_common8EncodingE',
        0x15f7f0: '_ZN14CITypesFactory12createStringERKN4util14UnicodeString8E',
        0x15f8b0: '_ZN4util20SharedPtrDefaultBaseC2ERKS0_',
        0x15f700: '_ZN4util20SharedPtrDefaultBaseD2Ev',
    }
    for address, name in imports.items():
        if plt_import(elf, address) != name:
            raise ValueError('Unsupported native string operation')
    states = sorted(s['value'] for s in dynamic.symbols
                    if s['name'].startswith('_ZTVN5media') and 'CFP' in s['name']
                    and 'Factory' not in s['name'])
    if dynamic.relocated_word(0x6cc008) != 0x268b28:
        raise ValueError('Unexpected track implementation play method')
    # Both single-recipient and broadcast NotifyPlayError paths load the
    # raw error from event +0x20 and call the listener's +0x24 method.
    if (dynamic.relocated_word(0x6c6910) != 0x1da6a0 or
            dynamic.relocated_word(0x6cc0ac) != 0x265a14 or
            elf.word(0x6cc080) != 0xffffffdc):
        raise ValueError('Unexpected NotifyPlayError event or secondary listener')
    for address, expected in {
            0x1da708: 0xe5952020, 0x1da70c: 0xe5933024,
            0x1da754: 0xe5952020, 0x1da75c: 0xe5933024,
            0x265a14: 0xe2400024, 0x265a18: 0xeaffffff,
            0x265a20: 0xe5906068, 0x265a2c: 0xe1560001,
            0x265a5c: 0xe352000c}.items():
        if elf.word(address) != expected:
            raise ValueError('Unexpected NotifyPlayError ABI at %#x' % address)
    phoff = struct.unpack_from('<I', elf.raw, 28)[0]
    phstep, phcount = struct.unpack_from('<HH', elf.raw, 42)
    headers = [struct.unpack_from('<8I', elf.raw, phoff + i * phstep)
               for i in range(phcount)]
    for slot in [0x6cc008, 0x6cc0ac] + [address + 8 + 0x64 for address in states]:
        writable = [h for h in headers if h[0] == 1 and h[2] <= slot
                    and slot + 4 <= h[2] + h[5] and h[6] == 6]
        relro = [h for h in headers if h[0] == 0x6474e552 and
                 h[2] <= slot < h[2] + h[5]]
        if len(writable) != 1 or relro:
            raise ValueError('Hook slot is not writable non-executable data')
    ranges = [(0x1da6a0, 0xc8), (0x265a14, 0x128),
              (0x2765c4, 0x1c), (0x268b28, 0xdc), (0x323e1c, 0x38),
              (0x33145c, 0xc), (0x323bac, 0x20), (0x3254d0, 0xa4), (0x325208, 0x184),
              (0x3329d8, 0x84), (0x3304b8, 0x40), (0x303b24, 0x180),
              (0x304188, 0x248), (0x2305bc, 0xc)]
    lines = ['/* Generated from the hash-pinned P5092 image; never installed separately. */',
             '#define FP_MEDIA_IMAGE_BYTES %du' % len(elf.raw),
             'static const unsigned char fp_image_sha512[64] = {' +
             ','.join('0x%02x' % b for b in hashlib.sha512(elf.raw).digest()) + '};',
             'struct fp_memory_gate { uintptr_t address; size_t size; const unsigned char *bytes; };']
    for index, (address, size) in enumerate(ranges):
        lines.append('static const unsigned char fp_bytes_%d[] = {%s};' % (
            index, ','.join('0x%02x' % b for b in elf.read(address, size))))
    lines.append('static const struct fp_memory_gate fp_memory_gates[] = {')
    lines.extend('{0x%x, %du, fp_bytes_%d},' % (a, n, i) for i, (a, n) in enumerate(ranges))
    lines.extend(['};', 'static const uintptr_t fp_fqn_slots[] = {'])
    lines.extend('0x%x,' % (address + 8 + 0x64) for address in states)
    lines.append('};')
    return '\n'.join(lines) + '\n'


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('media', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    args.output.write_text(prepare(args.media))
