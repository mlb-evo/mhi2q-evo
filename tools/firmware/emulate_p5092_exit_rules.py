#!/usr/bin/env python3
"""Apply the saved ExitView validity rules to a decoded model with native ARM.

The identifier is decoded by the native model (emulate_p5092_exit_identifier),
then libPathfinderApp 0xA2A278 applies rule types in turn to its legs. The
ValidityRuleManager and its ValidityRules objects are synthetic copies of the
saved validityrules.xml, laid out as the native parser (0x2F6444..0x2F7470)
stores them and served through the native ValidityRules vtable. Local saved
firmware only, no HU access. After each rule type the native encoder 0xA258D0
builds the identifier through mocked SDString imports.
"""
import hashlib
import struct
import sys
import xml.etree.ElementTree as ET
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.emulate_p5092_exit_identifier import (  # noqa: F401
    DESCRIPTOR_OFFSET, MODEL_OFFSET, OBJECT, PATHFINDER_SHA256, STRING_COPY, STRING_COPY_CTOR, STRING_CTOR,
    STRING_DTOR, run as decode)
from tools.firmware.emulate_p5092_kdk_input import MEMORY

RULES_SHA256 = '898414d9841bc20b1ff66d588529aed663b23640aa08c3a169336382a451fa7a'
APPLY_RULES = 0xA2A278
ENCODE_IDENTIFIER = 0xA258D0
# SDString imports used by the encoder, bound through the pinned .rel.plt.
STRING_FORMAT, STRING_APPEND, STRING_APPEND_C, STRING_ASSIGN_C = 0x6F1F4, 0x6F5A8, 0x6F050, 0x6F734
ENCODER_FORMATS = ('%02X-', '%X%X%X%X', '%X%X%X%X%X%X')
MANAGER_GLOBAL = 0x1742004  # .bss slot read by 0x2F4D6C
RULES_VTABLE = 0x1709020
PINNED_WORDS = {APPLY_RULES: 0xE92D41F0, ENCODE_IDENTIFIER: 0xE92D4FF0, 0x2F4D6C: 0xE92D40F0, 0x2F6224: 0xE92D4070,
                0x2F7C48: 0xE5900004, 0x2F8900: 0xE92D4FF0}
# Attribute codes stored by 0x2F6444 (+24 rule type, +28 maneuver, +32 geometry).
RULE_TYPES = {'general': 0, 'reduced': 1, 'minimal': 2}
MANEUVERS = {'first': 0, 'linked': 1}
GEOMETRIES = {'standard': 0, 'bifurcation': 1}
# Setter switches 0x2F7D48..0x2F7E30 bind each XML name to its object offset.
NUMBER_OFFSETS = {
    'numberOfLanesExitRoad': 4, 'numberOfLanesOtherRoad': 8, 'numberOfLanesTotal': 12,
    'numberOfEntranceLanes': 16,
    'numberForkOuterExitRoad': 20, 'numberForkMiddleExitRoad': 24, 'numberForkInnerExitRoad': 28,
    'numberForkOuterOtherRoad': 32, 'numberForkMiddleOtherRoad': 36, 'numberForkInnerOtherRoad': 40,
    'numberMergeOuterExitRoad': 44, 'numberMergeMiddleExitRoad': 48, 'numberMergeInnerExitRoad': 52,
    'numberMergeOuterOtherRoad': 56, 'numberMergeMiddleOtherRoad': 60, 'numberMergeInnerOtherRoad': 64,
}
BOOL_OFFSETS = {'middleLaneSplitAllowed': 68, 'isLinkAllowed': 69, 'sideRoadMain': 70,
                'sideRoadExit': 71, 'recommendedLanes': 72, 'HOVLanesAllowed': 88}
COMBINATIONS = 76
RULES_BYTES = 96
# std::map node (0x2F6224): links at +8/+12, key +16/+20/+24, value pointer +28.
NODE_LEFT, NODE_RIGHT, NODE_KEY, NODE_VALUE, NODE_BYTES = 8, 12, 16, 28, 40
MANAGER_ROOT = 8  # header node at +4, root at header +4
LEG_RESULT = 52
AREA = MEMORY + 0x10000
AREA_BYTES = 0xC000
ENCODED = AREA + AREA_BYTES  # SDString object receiving each identifier


def rulesets(path):
    data = Path(path).read_bytes()
    if hashlib.sha256(data).hexdigest() != RULES_SHA256:
        raise ValueError('Changed saved validityrules.xml')
    root = ET.fromstring(data.decode('utf-8-sig'))
    result = {}
    for node in root.findall('ruleset'):
        kind = node.get('ruletype')
        if kind not in RULE_TYPES:
            continue  # the "default" set is not reachable through 0xA2A278
        key = (RULE_TYPES[kind], MANEUVERS[node.get('maneuvertype')],
               GEOMETRIES[node.get('geometrytype')])
        values = {e.get('name'): e.get('value') for e in node if e.tag in ('number', 'bool')}
        combos = [[int(x, 0) for x in e.get('exits').split(';')] for e in node.findall('exitcombination')]
        result[key] = dict(numbers={n: int(values[n]) for n in NUMBER_OFFSETS},
                           bools={n: values[n] == 'true' for n in BOOL_OFFSETS}, combinations=combos)
    complete = root.find("bool[@name='useCompleteLaneReduction']").get('value') == 'true'
    return result, complete


def check(elf):
    for address, expected in PINNED_WORDS.items():
        if elf.word(address) != expected:
            raise ValueError('Changed rule instruction at %#x' % address)


def install(m, sets, complete):
    cursor = [AREA]

    def take(size):
        address = cursor[0]
        cursor[0] += (size + 15) & ~15
        if cursor[0] > AREA + AREA_BYTES:
            raise ValueError('Synthetic rule area exhausted')
        m.u.mem_write(address, bytes(size))
        return address

    manager = take(32)
    m.u.mem_write(manager, bytes([complete]))
    nodes = []
    for key in sorted(sets, key=lambda k: (k[2], k[1], k[0])):  # 0x2F6224 key order
        rules = sets[key]
        obj = take(RULES_BYTES)
        m.words(obj, RULES_VTABLE)
        for name, offset in NUMBER_OFFSETS.items():
            m.words(obj + offset, rules['numbers'][name])
        for name, offset in BOOL_OFFSETS.items():
            m.u.mem_write(obj + offset, bytes([rules['bools'][name]]))
        inner = take(12 * len(rules['combinations']))
        for i, combo in enumerate(rules['combinations']):
            values = take(4 * len(combo))
            m.words(values, *combo)
            end = values + 4 * len(combo)
            m.words(inner + 12 * i, values, end, end)
        end = inner + 12 * len(rules['combinations'])
        m.words(obj + COMBINATIONS, inner, end, end)
        node = take(NODE_BYTES)
        m.words(node + NODE_KEY, key[0], key[1], key[2], obj)
        nodes.append(node)
    for node, following in zip(nodes, nodes[1:]):  # right-leaning ordered chain
        m.words(node + NODE_RIGHT, following)
    m.words(manager + MANAGER_ROOT, nodes[0] if nodes else 0)
    m.words(MANAGER_GLOBAL, manager)


def _signed(value):
    return value - (1 << 32) if value & (1 << 31) else value


def string_mocks(elf, m, strings):
    """SDString imports the encoder and its callers use, over a Python dict of
    string objects by address."""
    from unicorn.arm_const import UC_ARM_REG_SP  # emulation only; fixtures import this module

    def ctor():
        strings[m.args()[0]] = ''
        m.ret(m.args()[0])

    def assign():
        target, source = m.args()[:2]
        strings[target] = strings[source]
        m.ret(target)

    def format_():
        target, fmt = m.args()[:2]
        text = elf.string(fmt)
        if text not in ENCODER_FORMATS:
            raise ValueError('Unexpected encoder format %r' % text)
        count = text.count('%')
        values = list(m.args()[2:4])
        if count > 2:
            values += m.read_words(m.u.reg_read(UC_ARM_REG_SP), count - 2)
        strings[target] = text % tuple(values[:count])
        m.ret(target)

    def append():
        target, source = m.args()[:2]
        strings[target] += strings[source]
        m.ret(target)

    def append_c():
        target, source = m.args()[:2]
        strings[target] += elf.string(source)
        m.ret(target)

    def assign_c():
        target, source = m.args()[:2]
        strings[target] = elf.string(source)
        m.ret(target)

    m.mocks.update({STRING_CTOR: ctor, STRING_COPY: assign, STRING_COPY_CTOR: assign,
                    STRING_DTOR: lambda: m.ret(),
                    STRING_FORMAT: format_, STRING_APPEND: append, STRING_APPEND_C: append_c,
                    STRING_ASSIGN_C: assign_c})


def run(elf, rules, identifier, rule_types):
    """rules: rulesets() result. Applies each rule type in turn to the decoded
    model, as 0x3FB670 does, and encodes the identifier after each. Returns
    the decoded result, then per stage each leg's +52 result and the
    identifier, and the final legs."""
    sets, complete = rules
    out = {}

    def apply(m, result):
        out['decoded'] = result
        if result != 1:
            return result
        install(m, sets, complete)
        string_mocks(elf, m, m.sdk_strings)
        descriptor = OBJECT + MODEL_OFFSET + DESCRIPTOR_OFFSET
        out['stages'] = []
        for rule_type in rule_types:
            m.execute(APPLY_RULES, descriptor, rule_type)
            results, leg = [], descriptor
            while leg:
                results.append(_signed(m.read_words(leg + LEG_RESULT, 1)[0]))
                leg = m.read_words(leg, 1)[0]
            m.execute(ENCODE_IDENTIFIER, ENCODED, descriptor)
            out['stages'].append(dict(leg_results=results, encoded=m.sdk_strings[ENCODED]))
        return result

    state = decode(elf, identifier, full=True, after=apply)
    row = dict(identifier=identifier, rule_types=list(rule_types), decoded=out['decoded'])
    if out['decoded'] != 1:
        return row
    row.update(stages=out['stages'],
               legs=[dict((k, leg[k]) for k in ('header', 'directions', 'recommended', 'route',
                                                 'records', 'extras')) for leg in state['legs']])
    return row


if __name__ == '__main__':
    from tools.firmware.inspect_p5092_wireless_path import SavedELF
    import json
    elf = SavedELF(Path(sys.argv[1]), PATHFINDER_SHA256)
    check(elf)
    rules = rulesets(sys.argv[2])
    for identifier in sys.argv[3:]:
        print(json.dumps(run(elf, rules, identifier, (0, 1))))
