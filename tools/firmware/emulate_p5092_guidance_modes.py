#!/usr/bin/env python3
"""Check saved GuidanceView mode names and configuration-set arbitration.

Only hash-pinned ARM slices execute, locally. Original XML priorities are
injected into the recovered configurator table; XML parsing, locks, tracing,
and SDString construction are receivers. The presentation priority-constructor
slice uses preallocated storage; its arbiter consumes synthetic available
views. This does not run upstream availability detection, initialize
renderers, or contact a head unit.
"""

import argparse
import hashlib
import json
from pathlib import Path
import sys
import xml.etree.ElementTree as ET

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.emulate_p5092_kdk_input import (
    BUFFER, INPUT, OBJECT, OUTPUT, PATHFINDER_SHA256, STACK, STOP, Machine,
)
from tools.firmware.inspect_p5092_wireless_path import SavedELF

MODE_NAMES = (
    'KDK', 'ExitView', 'Default', 'StraightAhead', 'DestinationFlag',
    'UTurn', 'Compass', 'PrepareMode', 'SignPost',
)
XML_NAMES = (
    'kdk', 'exitview', 'default', 'straightahead', 'destinationflag',
    'uturn', 'compass', 'preparemode', 'signpost',
)
SETS = ('kdk', 'exitview', 'default')
NAME_FUNCTION = 0x5536B0
SELECT_SET = 0xA3C3A0
GET_PRIORITY = 0xA44AA8
PRIORITY_TABLE = 0x2A8
CONFIG = INPUT + 0x1000
PRESENTATION_SHA256 = '754ffab273dacc4cbb9c980775c2fe3c2561ff23e2999ca3ddd56586567ae7de'
VIEW_NAMES = ('Follow', 'KDK', 'ExitView', 'UTurn', 'Destination',
              'Offroad', 'Exception', 'Prepare', 'None')


def inspect_presentation(elf):
    from unicorn.arm_const import UC_ARM_REG_R4, UC_ARM_REG_R5

    for address, word in ((0x6323F8, 0xE58D001C),
                          (0x63251C, 0xE1A00004),
                          (0x62F878, 0xE92D41F0),
                          (0x62D020, 0xE5913000)):
        if elf.word(address) != word:
            raise ValueError('Changed presentation instruction at %#x' % address)
    m = Machine(elf)
    m.words(OBJECT + 0x48, BUFFER, BUFFER, BUFFER + 8 * 4)
    m.u.reg_write(m.sp, STACK)
    m.u.reg_write(m.regs[0], 4)
    m.u.reg_write(UC_ARM_REG_R4, OBJECT)
    m.u.reg_write(UC_ARM_REG_R5, OBJECT + 0x48)
    m.u.emu_start(0x6323F8, 0x63251C, count=1000)
    assert m.u.reg_read(m.pc) == 0x63251C
    priority = m.read_words(BUFFER, 8)
    assert priority == (4, 5, 3, 7, 2, 1, 0, 6), priority
    assert m.read_words(OBJECT + 0x4C, 1) == (BUFFER + 8 * 4,)
    # Trace-disabled membership and arbitration execute their actual ARM loops.
    m.mocks[0x4FA90] = lambda: m.ret(0)
    m.mocks[0x63251C] = lambda: m.u.reg_write(m.pc, STOP)
    cases = []
    for mask in range(1 << len(priority)):
        available = [i for i in range(8) if mask & (1 << i)]
        nodes = [OUTPUT + 0x100 + i * 12 for i in range(len(available))]
        m.words(OUTPUT, nodes[0] if nodes else OUTPUT,
                nodes[-1] if nodes else OUTPUT)
        for i, (node, value) in enumerate(zip(nodes, available)):
            m.words(node, nodes[i + 1] if i + 1 < len(nodes) else OUTPUT,
                    nodes[i - 1] if i else OUTPUT, value)
        expected = next((v for v in priority if v in available), 8)
        actual = m.run(0x62F878, OBJECT, OUTPUT)
        assert actual == expected, (available, actual, expected)
        cases.append({'available': available, 'selected': actual})
    return {'library_sha256': elf.sha256,
            'constructor_priority': priority,
            'constructor_priority_names': [VIEW_NAMES[v] for v in priority],
            'available_subset_cases': cases}


def inspect(elf, xml_root):
    for address, word in ((NAME_FUNCTION, 0xE92D4010),
                          (SELECT_SET, 0xE92D4FF8),
                          (GET_PRIORITY, 0xE92D4070),
                          (0xA3C424, 0xE15B0007),
                          (0xA3C428, 0x81A09004),
                          (0xA44AF8, 0xE7954104)):
        if elf.word(address) != word:
            raise ValueError('Changed GuidanceView instruction at %#x' % address)
    m = Machine(elf)
    captured = []

    def capture_string():
        target, source, _, _ = m.args()
        captured.append(elf.string(source))
        m.ret(target)

    m.mocks[0x6F734] = capture_string
    for mode, expected in enumerate(MODE_NAMES):
        m.run(NAME_FUNCTION, OUTPUT, mode)
        assert captured[-1] == expected, (mode, captured[-1], expected)

    # Trace scope and lock ownership bookkeeping do not affect priority values.
    for address in (0xA39634, 0x70010, 0x419A38):
        m.mocks[address] = lambda: m.ret()

    def lock_receiver():
        m.words(m.args()[0], 0, 0, 0)
        m.ret()

    m.mocks[0x45CCDC] = lock_receiver
    m.words(OBJECT + 0x54, INPUT)
    m.words(INPUT + 0xC, OUTPUT)
    m.words(OUTPUT + 0xCC, CONFIG, 0)  # No shared-pointer control block.
    matrix = []
    sources = []
    for name in SETS:
        path = xml_root / ('guidanceview_%s_328x181.xml' % name)
        priorities = {e.attrib['name']: int(e.attrib['priority'])
                      for e in ET.parse(path).getroot().findall(
                          './drawingmodes/drawingmode')}
        matrix.append(priorities)
        sources.append({'file': str(path),
                        'sha256': hashlib.sha256(path.read_bytes()).hexdigest()})

    def run_row(mode, priorities):
        m.words(CONFIG + PRIORITY_TABLE + mode * len(SETS) * 4, *priorities)
        result = m.run(SELECT_SET, OBJECT, mode)
        # Native starts with Default and replaces it only on strict unsigned >.
        winner, highest = 2, 0
        for index, value in enumerate(priorities):
            if value > highest:
                winner, highest = index, value
        assert result == winner, (mode, priorities, result, winner)
        return SETS[result]

    rows = []
    for mode, name in enumerate(XML_NAMES):
        priorities = [p.get(name, 0) for p in matrix]
        rows.append({'mode': mode, 'name': MODE_NAMES[mode],
                     'declared_in_xml': [name in p for p in matrix],
                     'priorities': priorities, 'selected_set': run_row(mode, priorities)})
    tie_cases = []
    for priorities in ((0, 0, 0), (1, 1, 1), (0, 2, 2), (3, 2, 1)):
        tie_cases.append({'priorities': priorities,
                          'selected_set': run_row(0, priorities)})
    return {'library_sha256': elf.sha256, 'xml_sources': sources,
            'set_order': SETS, 'modes': rows, 'tie_cases': tie_cases,
            'omitted_xml_priority_policy': 'Synthetic zero, not a native parser-default proof',
            'scope': __doc__}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('library', type=Path)
    parser.add_argument('presentation_library', type=Path)
    parser.add_argument('xml_root', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    result = inspect(SavedELF(args.library, PATHFINDER_SHA256), args.xml_root)
    result['presentation'] = inspect_presentation(
        SavedELF(args.presentation_library, PRESENTATION_SHA256))
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(result, indent=2) + '\n')
    print('Verified %d native mode names, %d profile choices, %d tie cases, '
          '%d presentation candidate subsets' % (
              len(MODE_NAMES), len(result['modes']), len(result['tie_cases']),
              len(result['presentation']['available_subset_cases'])))


if __name__ == '__main__':
    main()
