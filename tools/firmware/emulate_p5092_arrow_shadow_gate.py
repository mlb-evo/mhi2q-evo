#!/usr/bin/env python3
"""Execute the shared map-arrow shadow gate in hash-pinned saved ARM.

Local Unicorn, synthetic flags and a shadow-constructor receiver only. This is
not a KDK callgraph, a shadow mesh recovery, or a rendered pixel comparison.
"""
import argparse
import itertools
import json
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.emulate_p5092_kdk_input import INPUT, OBJECT, STACK, STOP, PATHFINDER_SHA256
from tools.firmware.emulate_p5092_kdk_road import RoadMachine
from tools.firmware.emulate_p5092_kdk_render_inputs import defaults
from tools.firmware.inspect_p5092_wireless_path import SavedELF

GATE = 0x13739A0
END = 0x13739D8
CONSTRUCT_SHADOW = 0x136F724
USE_3D = 0xD4
SHADOW = 0x591
DEFAULT_BOOLEAN_START = 0xEB1F48
DEFAULT_BOOLEAN_END = 0xEB1F6C
WORDS = {GATE: 0xE5D230D4, GATE + 8: 0x1A00000A,
         GATE + 12: 0xE5D22591, 0xEB1F4C: 0xE5C46591}


def verify(elf):
    from unicorn.arm_const import UC_ARM_REG_R5, UC_ARM_REG_R8
    for address, expected in WORDS.items():
        assert elf.word(address) == expected, hex(address)
    native, _ = defaults(elf)
    native.u.emu_start(DEFAULT_BOOLEAN_START, DEFAULT_BOOLEAN_END, count=20)
    shadow_default = native.u.mem_read(OBJECT + SHADOW, 1)[0]
    assert shadow_default == 1
    records = []
    for use_3d, shadow, eligible in itertools.product((0, 1), repeat=3):
        m = RoadMachine(elf)
        m.u.mem_write(INPUT + USE_3D, bytes([use_3d]))
        m.u.mem_write(INPUT + SHADOW, bytes([shadow]))
        m.words(OBJECT + 0x298, INPUT + 0x600)
        m.words(STACK + 0xC, INPUT + 0x700)
        m.words(STACK + 0x20, INPUT + 0x800)
        calls = []
        m.mocks[CONSTRUCT_SHADOW] = lambda: (calls.append(True), m.ret())
        m.mocks[END] = lambda: m.u.reg_write(m.pc, STOP)
        m.u.reg_write(m.sp, STACK)
        m.u.reg_write(m.lr, STOP)
        m.u.reg_write(m.regs[1], eligible)
        m.u.reg_write(m.regs[2], INPUT)
        m.u.reg_write(UC_ARM_REG_R5, OBJECT)
        m.u.reg_write(UC_ARM_REG_R8, INPUT + 0x900)
        m.u.emu_start(GATE, STOP, count=100)
        assert m.u.reg_read(m.pc) == STOP
        assert len(calls) == int(not use_3d and shadow and eligible)
        records.append(dict(use_3d=use_3d, shadow=shadow, eligible=eligible,
                            constructor_calls=len(calls)))
    return dict(arrow_shadow_default=shadow_default, cases=records,
                scope='Shared map-arrow gate only; KDK shadow mesh/material not recovered')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('pathfinder', type=Path)
    args = parser.parse_args()
    print(json.dumps(verify(SavedELF(args.pathfinder, PATHFINDER_SHA256)), indent=2))


if __name__ == '__main__':
    main()
