#!/usr/bin/env python3
"""Execute the saved single-maneuver ExitView identifier construction.

libPathfinderApp 0x3FBC28 turns one junction's lane data into the general and
reduced identifiers: record builder 0x3FAFB8, model 0xA27928, validity rules
0xA2A278 and encoder 0xA258D0 run unchanged. The lane-data object is laid out
as emulate_p5092_exit_records places it, the rules as
emulate_p5092_exit_rules installs them, SDString imports are mocked. Local
saved firmware only, no HU access.
"""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.emulate_p5092_exit_axis import machine
from tools.firmware.emulate_p5092_exit_records import check as check_records, place
from tools.firmware.emulate_p5092_exit_rules import AREA, AREA_BYTES, check as check_rules, install, string_mocks
from tools.firmware.emulate_p5092_kdk_input import PATHFINDER_SHA256  # noqa: F401

BUILD_IDENTIFIERS = 0x3FBC28
PINNED_WORDS = {BUILD_IDENTIFIERS: 0xE92D4FF0, 0xA27928: 0xE92D41F0, 0xA25550: 0xE3510000}
GENERAL, REDUCED = AREA + AREA_BYTES + 0x40, AREA + AREA_BYTES + 0x80  # SDString objects


def check(elf):
    check_records(elf)
    check_rules(elf)
    for address, expected in PINNED_WORDS.items():
        if elf.word(address) != expected:
            raise ValueError('Changed identifier construction instruction at %#x' % address)


def run(elf, rules, junction):
    """rules: emulate_p5092_exit_rules.rulesets(); junction: as for
    emulate_p5092_exit_records.run (override is not used)."""
    m = machine(elf)
    strings = {GENERAL: '', REDUCED: ''}
    string_mocks(elf, m, strings)
    install(m, *rules)
    address = place(m, junction)
    m.execute(BUILD_IDENTIFIERS, address, GENERAL, REDUCED)
    return dict(result=m.u.reg_read(m.regs[0]), general=strings[GENERAL], reduced=strings[REDUCED])


if __name__ == '__main__':
    import json
    from tools.firmware.inspect_p5092_wireless_path import SavedELF
    from tools.firmware.emulate_p5092_exit_rules import rulesets
    elf = SavedELF(Path(sys.argv[1]), PATHFINDER_SHA256)
    check(elf)
    rules = rulesets(sys.argv[2])
    for line in sys.argv[3:]:
        print(json.dumps(run(elf, rules, json.loads(line))))
