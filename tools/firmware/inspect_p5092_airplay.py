#!/usr/bin/env python3
"""Read-only, hash-pinned inspection of the supplied P5092 libairplay.so.

Verified with pyelftools 0.32 and capstone 5.0.6. Does not execute the target ELF.
Addresses below are ELF virtual addresses, not process addresses. The hash gate
prevents accidentally applying this build's offsets to another firmware.
"""

import argparse
import hashlib
import io
import json
import struct
from pathlib import Path

EXPECTED_SHA256 = "01c116b1674215daa0602d556a6d9b2eb48c2113ca294ea1f5d58787e3f656f2"
EXPECTED_SIZE = 763420
BOUNDARIES = {
    "AirPlayReceiverSessionSetSecurityInfo": (0x28DB4, [0x2F9EC]),
    "AirPlayCopyServerInfo": (0x22254, [0x301E0]),
    "AirPlayReceiverSessionSetup": (0x272B8, [0x2F790]),
    "AirPlayReceiverSessionTearDown": (0x26B60, [0x275FC, 0x2EC48, 0x30B10]),
    "AirPlayReceiverSessionSendCommand": (
        0x28460, [0x1DEE8, 0x28724, 0x28840, 0x28900, 0x28A34, 0x28AC4, 0x28B98, 0x295D4]
    ),
}
EXTRA_SYMBOLS = [
    "H264ConvertAVCCtoAnnexBHeader",
    "AES_CTR_Init", "AES_CTR_Update", "AES_CTR_Final", "AirPlay_DeriveAESKeySHA512",
    "AirPlayReceiverSessionPlatformCopyProperty",
    "AirPlayReceiverSessionPlatformControl",
    "AirPlayReceiverSessionScreen_CopyDisplaysInfo",
    "AirPlayReceiverSessionScreen_Setup",
    "AirPlayReceiverSessionScreen_SetSecurityInfo",
    "AirPlayReceiverSessionScreen_ProcessFrames",
    "AirPlayReceiverSessionScreen_StartSession",
    "AirPlayReceiverSessionRequestUI",
    "AirPlay_DeriveAESKeySHA512ForScreen",
    "ScreenCopyMain",
    "CFPropertyListCreateData",
    "CFStringGetCString",
    "CFGetTypeID",
    "CFNumberGetValue",
    "CFLNumberGetValue",
]
# Stripped helpers and callers needed to assess the ABI independently of names.
WINDOWS = [
    (0x30190, 0x30250), (0x2F764, 0x2F808), (0x30AE0, 0x30B60),
    (0x2EC10, 0x2EC68), (0x26F9C, 0x272B8), (0x28CF0, 0x28DB4),
]


def require(condition, message):
    if not condition:
        raise ValueError(message)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path)
    parser.add_argument("output_dir", type=Path, help="new directory for JSON and disassembly")
    args = parser.parse_args()
    raw = args.binary.read_bytes()
    digest = hashlib.sha256(raw).hexdigest()
    require(len(raw) == EXPECTED_SIZE and digest == EXPECTED_SHA256,
            "Unrecognized ELF: this inspector only accepts the verified P5092 SHA-256. "
            f"Received size={len(raw)}, sha256={digest}")

    from elftools.elf.elffile import ELFFile
    from capstone import Cs, CS_ARCH_ARM, CS_MODE_ARM, CS_MODE_LITTLE_ENDIAN
    from capstone.arm import ARM_OP_IMM, ARM_OP_MEM, ARM_REG_PC

    elf = ELFFile(io.BytesIO(raw))
    require(elf.elfclass == 32 and elf.little_endian and elf['e_machine'] == 'EM_ARM',
            "Expected ELF32 little-endian ARM")
    symbols = list(elf.get_section_by_name('.dynsym').iter_symbols())
    defined = {s.name: s for s in symbols if s['st_shndx'] != 'SHN_UNDEF' and s.name}
    by_address = {s['st_value']: s.name for s in defined.values() if s['st_value']}
    segments = [(s['p_vaddr'], s.data()) for s in elf.iter_segments() if s['p_type'] == 'PT_LOAD']

    def read(address, count):
        for start, data in segments:
            if start <= address and address + count <= start + len(data):
                return data[address - start:address - start + count]
        raise ValueError(f"Unmapped file-backed address 0x{address:x}+{count}")

    plt = elf.get_section_by_name('.plt')
    relocations = list(elf.get_section_by_name('.rel.plt').iter_relocations())
    require(plt['sh_size'] == 20 + 12 * len(relocations), "Unexpected ARM PLT layout")
    plt_names = {}
    plt_symbols = {}
    for index, relocation in enumerate(relocations):
        name = symbols[relocation['r_info_sym']].name
        address = plt['sh_addr'] + 20 + 12 * index
        require(relocation['r_info_type'] == 22, "Expected R_ARM_JUMP_SLOT")
        plt_names[address] = name
        plt_symbols[name] = {'plt': hex(address), 'got': hex(relocation['r_offset'])}

    md = Cs(CS_ARCH_ARM, CS_MODE_ARM | CS_MODE_LITTLE_ENDIAN)
    md.detail = True
    md.skipdata = True
    boundaries = {}
    for name, (address, callsites) in BOUNDARIES.items():
        symbol = defined[name]
        require(symbol['st_value'] == address, f"Unexpected address for {name}")
        require(symbol['st_info']['bind'] == 'STB_GLOBAL' and
                symbol['st_other']['visibility'] == 'STV_DEFAULT', f"Non-preemptible {name}")
        for callsite in callsites:
            insn = next(md.disasm(read(callsite, 4), callsite))
            require(insn.mnemonic == 'bl' and insn.operands[0].type == ARM_OP_IMM and
                    plt_names.get(insn.operands[0].imm) == name,
                    f"PLT call mismatch at 0x{callsite:x}")
        boundaries[name] = {
            'definition': hex(address), 'size': symbol['st_size'], **plt_symbols[name],
            'verified_callers': [hex(a) for a in callsites],
        }

    dynamic = list(elf.get_section_by_name('.dynamic').iter_tags())
    require(not any(t.entry.d_tag == 'DT_SYMBOLIC' or
                    (t.entry.d_tag == 'DT_FLAGS' and t.entry.d_val & 2) for t in dynamic),
            "Unexpected symbolic binding")
    # Concrete comparisons, not a heuristic search for the bytes 110 and 111.
    dispatch = []
    for address, mnemonic, operands in [
        (0x27568, 'cmp', 'r0, #0x64'), (0x27570, 'blo', '#0x27510'),
        (0x27574, 'cmp', 'r0, #0x65'), (0x27578, 'bls', '#0x27614'),
        (0x2757C, 'cmp', 'r0, #0x6e'), (0x27580, 'bne', '#0x27510'),
        (0x27590, 'bl', '#0x26f9c'),
    ]:
        insn = next(md.disasm(read(address, 4), address))
        require((insn.mnemonic, insn.op_str) == (mnemonic, operands),
                f"Unexpected stream dispatch at 0x{address:x}")
        dispatch.append({'address': hex(address), 'instruction': f'{mnemonic} {operands}'})
    require(read(0x9DF24 + 8, 7) == b'210.81\0', "Unexpected sourceVersion constant")

    def describe(address):
        try:
            data = read(address, 128)
        except ValueError:
            return ''
        cf_string = data.startswith(bytes.fromhex('56070100ffffff7f'))
        value = data[8:] if cf_string else data
        value = value.split(b'\0', 1)[0]
        if value and all(32 <= b <= 126 for b in value):
            return ('CFSTR ' if cf_string else '') + repr(value.decode('ascii'))
        return ''

    listing = [
        f"SHA-256 {digest}",
        "All addresses are ELF VA. ARM linear disassembly can include literal pools.",
        "GOT-relative string annotations are candidates; verify the consuming ADD instruction.",
    ]
    ranges = [(defined[n]['st_value'], defined[n]['st_value'] + defined[n]['st_size'], n)
              for n in [*BOUNDARIES, *EXTRA_SYMBOLS]]
    ranges += [(a, b, 'stripped helper/caller window') for a, b in WINDOWS]
    got = elf.get_section_by_name('.got')['sh_addr']
    for start, end, name in ranges:
        listing.append(f'\n### {name} 0x{start:x}..0x{end:x}')
        for insn in md.disasm(read(start, end - start), start):
            note = ''
            if insn.id and insn.mnemonic.startswith('b') and insn.operands and insn.operands[0].type == ARM_OP_IMM:
                target = insn.operands[0].imm
                note = (plt_names[target] + '@PLT') if target in plt_names else by_address.get(target, '')
            if (insn.id and insn.mnemonic == 'ldr' and len(insn.operands) > 1 and
                    insn.operands[1].type == ARM_OP_MEM and insn.operands[1].mem.base == ARM_REG_PC):
                literal = insn.address + 8 + insn.operands[1].mem.disp
                value = struct.unpack('<I', read(literal, 4))[0]
                text = describe(value)
                if not text:
                    candidate = describe((value + got) & 0xffffffff)
                    text = 'GOT-relative candidate ' + candidate if candidate else ''
                note = f'literal@0x{literal:x}=0x{value:x} {text}'
            listing.append(f'{insn.address:08x}  {insn.mnemonic:9} {insn.op_str:44} ; {note}')

    report = {
        'input': str(args.binary.resolve()), 'sha256': digest, 'size': len(raw),
        'elf': 'ELF32 little-endian ARM EABI5', 'sourceVersion': '210.81',
        'needed': [t.needed for t in dynamic if t.entry.d_tag == 'DT_NEEDED'],
        'boundaries': boundaries, 'setup_dispatch': dispatch,
        'cf_exports': {n: hex(s['st_value']) for n, s in sorted(defined.items()) if n.startswith('CF')},
        'limitations': [
            'Static checks only; no target code executed and no runtime binding verified.',
            'Listed callsites are verified examples, not an exhaustive control-flow analysis.',
            'No dio_manager or Cinemo ABI verification is performed by this inspector.',
        ],
    }
    args.output_dir.mkdir(parents=True, exist_ok=False)
    (args.output_dir / 'inventory.json').write_text(json.dumps(report, indent=2) + '\n')
    (args.output_dir / 'boundaries.disasm.txt').write_text('\n'.join(listing) + '\n')
    print(f'P5092 / sourceVersion 210.81: {sum(len(c[1]) for c in BOUNDARIES.values())} PLT callsites verified')
    print(f'Reports: {args.output_dir.resolve()}')


if __name__ == '__main__':
    try:
        main()
    except (ValueError, OSError, ImportError) as error:
        raise SystemExit(str(error)) from error
