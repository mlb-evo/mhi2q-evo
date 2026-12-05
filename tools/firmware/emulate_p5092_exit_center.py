#!/usr/bin/env python3
"""Execute saved OEM ExitView lane pitch and camera centering on the host.

This runs hash-pinned ARM scalar helpers, list copying/sorting and mean, with
synthetic list/config inputs. Heap allocation/deallocation and unused runtime
imports are receivers. It does not initialize a navigation process, render a
frame or contact a head unit. Numeric XML bindings are captured from their
native table-construction instruction slice, not guessed from field offsets.
"""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import sys
import xml.etree.ElementTree as ET

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.emulate_p5092_kdk_input import (
    PATHFINDER_SHA256, INPUT, OUTPUT, STACK,
)
from tools.firmware.emulate_p5092_kdk_geometry import GeometryMachine

STRIP_WIDTH = 0xEB0668
PITCH, HALF_WIDTH, CENTER = 0xEB06B8, 0xEB06F4, 0xEA350C
TABLE_BEGIN, TABLE_END, PIC_BASE = 0xEB6074, 0xEB65C0, 0x173CD30
CONFIG_SCALE, LANE_WIDTH, BORDER_WIDTH = 4, 0xC, 0xE8
GUARD_WIDTH, GUARD_VISIBLE, VISIBLE_LANES = 0x144, 0x590, 0x608
XML_SHA256 = 'b518cf7b23dec89aa61e5bf14db25d6e78b5074eaa9c471cfde2492d8b62ebe0'


def word(value):
    return struct.unpack('<I', struct.pack('<f', value))[0]


def number(value):
    return struct.unpack('<f', struct.pack('<I', value))[0]


def list_input(m, address, values):
    nodes = []
    for _ in values:
        m.u.reg_write(m.regs[0], 12)
        m.allocate()
        nodes.append(m.u.reg_read(m.regs[0]))
    m.words(address, nodes[0] if nodes else address, nodes[-1] if nodes else address)
    for i, (node, value) in enumerate(zip(nodes, values)):
        m.words(node, nodes[i + 1] if i + 1 < len(nodes) else address,
                nodes[i - 1] if i else address, word(value))


def bindings(elf):
    from unicorn.arm_const import UC_ARM_REG_R4, UC_ARM_REG_R7
    m = GeometryMachine(elf)
    m.u.reg_write(m.sp, STACK)
    m.u.reg_write(UC_ARM_REG_R4, PIC_BASE)
    m.u.reg_write(UC_ARM_REG_R7, INPUT)
    m.u.emu_start(TABLE_BEGIN, TABLE_END, count=1000)
    assert m.u.reg_read(m.pc) == TABLE_END
    result = {}
    for i in range(64):
        name, destination = m.read_words(STACK + 4 + i * 8, 2)
        if name and INPUT <= destination < INPUT + 0x1000:
            result[elf.string(name)] = destination - INPUT
    expected = {'LaneWidth': LANE_WIDTH, 'BorderMarkingWidth': BORDER_WIDTH,
                'GuardRailWidth': GUARD_WIDTH, 'NumberOfVisibleLanes': VISIBLE_LANES}
    for name, offset in expected.items():
        assert result[name] == offset, (name, result.get(name), offset)
    return result


def center(elf, preferred, possible, half_width):
    m = GeometryMachine(elf)
    list_input(m, INPUT, preferred)
    list_input(m, OUTPUT, possible)
    m.execute(CENTER, INPUT, OUTPUT, word(half_width))
    return number(m.u.reg_read(m.regs[0]))


def inspect(elf, xml):
    xml_bytes = xml.read_bytes()
    if hashlib.sha256(xml_bytes).hexdigest() != XML_SHA256:
        raise ValueError('Changed original ExitView XML')
    root = ET.fromstring(xml_bytes)
    values = {e.attrib['name']: e.attrib for e in root if 'name' in e.attrib}
    offsets = bindings(elf)
    for address, expected in ((PITCH, 0xEDD07A3A), (HALF_WIDTH, 0xEDD07A3A),
                              (CENTER, 0xE92D41F0)):
        assert elf.word(address) == expected, hex(address)
    scalar_cases = []
    lane = float(values['LaneWidth']['value'])
    border = float(values['BorderMarkingWidth']['value'])
    guard = float(values['GuardRailWidth']['value'])
    for scale in (.5, 1, 1.25, 2):
        for rails in (0, 1):
            for visible in (2, 4, 8):
                m = GeometryMachine(elf)
                m.floats(INPUT + CONFIG_SCALE, scale)
                m.floats(INPUT + LANE_WIDTH, lane)
                m.floats(INPUT + BORDER_WIDTH, border)
                m.floats(INPUT + GUARD_WIDTH, guard)
                m.u.mem_write(INPUT + GUARD_VISIBLE, bytes([rails]))
                m.floats(INPUT + VISIBLE_LANES, visible)
                m.execute(PITCH, INPUT)
                pitch = number(m.u.reg_read(m.regs[0]))
                m.execute(HALF_WIDTH, INPUT)
                half = number(m.u.reg_read(m.regs[0]))
                assert pitch == lane + scale * (2 * border + (guard if rails else 0))
                assert half == (visible - 1) * .5 * pitch
                scalar_cases.append(dict(scale=scale, guard_rails=rails, visible_lanes=visible,
                                         pitch=pitch, half_width=half))
    strip_cases = []
    # Raw selector values remain opaque until their paint/material dispatch is bound.
    # Native 136D67C/1370EFC use FF for the complete outer strip budget.
    for scale in (.5, 1, 2):
        for rails in (0, 1):
            for selector in (0, 6, 7, 0xff):
                m = GeometryMachine(elf)
                m.floats(INPUT + CONFIG_SCALE, scale)
                m.floats(INPUT + BORDER_WIDTH, border)
                m.floats(INPUT + GUARD_WIDTH, guard)
                m.u.mem_write(INPUT + GUARD_VISIBLE, bytes([rails]))
                m.execute(STRIP_WIDTH, INPUT, selector)
                actual = number(m.u.reg_read(m.regs[0]))
                expected = scale * (2 * border + (guard if rails else 0)) if selector == 0xff else .5 * scale
                assert actual == expected, (selector, actual, expected)
                strip_cases.append(dict(scale=scale, guard_rails=rails, selector=selector,
                                        native_width_budget=actual))
    vectors = [([], [], 2, 0), ([], [0, 1, 2], 2, 1), ([0], [], 2, 0),
               ([0], [-3, 2.1], 2, -.9000000953674316), ([0], [-4, 4], 2, 0),
               ([0, 2], [-1, 0, 2, 5], 2, 2), ([1, 3], [0, 1, 2, 3, 4], 2, 2),
               ([0], [0, 1, 2, 3], 2, 1), ([3], [0, 1, 2, 3], 2, 2),
               ([0, 1, 2, 3], [0, 1, 2, 3, 5], 2, 2),
               ([0, 1, 2, 3, 4], [0, 1, 2, 3, 4, 8], 2, 2)]
    centers = []
    for preferred, possible, half, expected in vectors:
        actual = center(elf, preferred, possible, half)
        assert actual == expected, (preferred, possible, actual, expected)
        centers.append(dict(preferred=preferred, possible=possible,
                            half_width=half, native_center=actual))
    defaults = GeometryMachine(elf)
    from unicorn.arm_const import UC_ARM_REG_R4, UC_ARM_REG_R3, UC_ARM_REG_S16
    defaults.u.reg_write(UC_ARM_REG_R4, INPUT)
    defaults.u.reg_write(UC_ARM_REG_S16, word(1))
    defaults.u.emu_start(0xEB1F28, 0xEB1F44, count=20)
    assert number(defaults.read_words(INPUT + 0x490, 1)[0]) == 1
    defaults.u.reg_write(UC_ARM_REG_R3, INPUT + 0x3e8)
    defaults.u.emu_start(0xEB22F8, 0xEB2344, count=30)
    near, far = map(number, defaults.read_words(INPUT + 0x498, 2))
    assert (near, far) == (40, 1000)
    return dict(camera_defaults=dict(CameraScale=1, CameraNearD=near, CameraFarD=far,
                                     initializer='0xeb1988',
                                     scope='Native scalar store slices; s16=1 follows EB1990/EB1AF4'),
                library_sha256=elf.sha256, xml_sha256=XML_SHA256,
                bindings={name: hex(offset) for name, offset in offsets.items()},
                pitch_function=hex(PITCH), half_width_function=hex(HALF_WIDTH),
                centering_function=hex(CENTER), scalar_cases=scalar_cases, centers=centers,
                strip_width_function=hex(STRIP_WIDTH), strip_width_cases=strip_cases,
                scope=__doc__,
                limitations=['Caller vector semantic labels need independent ABI binding',
                             'Camera pose setup and GPU not executed',
                             'Arrow longitudinal placement outside this proof'])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('library', type=Path)
    parser.add_argument('xml', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    result = inspect(SavedELF(args.library, PATHFINDER_SHA256), args.xml)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(result, indent=2) + '\n')
    print('OEM ExitView: %d scalar, %d centering and %d strip-width cases passed' % (
        len(result['scalar_cases']), len(result['centers']), len(result['strip_width_cases'])))


if __name__ == '__main__':
    main()
