#!/usr/bin/env python3
"""Execute native parser descriptor setup for KDK framing XML field locations.

Only descriptor construction executes; no XML parsing or maneuver classifier.
The roundabout-wrapper references are instruction checks, not a full callgraph.
"""
from pathlib import Path
import sys
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.emulate_p5092_kdk_road import RoadMachine
from tools.firmware.emulate_p5092_kdk_input import OBJECT, STACK

GOT = 0x173CD30
POSITION_BEGIN, POSITION_END = 0xEB690C, 0xEB6A8C
BOUNDARY_BEGIN, BOUNDARY_END = 0xEB9190, 0xEB9214


def fields(elf):
    from unicorn.arm_const import UC_ARM_REG_R4, UC_ARM_REG_R8, UC_ARM_REG_R9
    m = RoadMachine(elf)
    m.u.reg_write(m.sp, STACK)
    m.u.reg_write(UC_ARM_REG_R4, GOT)
    m.u.reg_write(UC_ARM_REG_R8, OBJECT)
    m.u.emu_start(POSITION_BEGIN, POSITION_END, count=200)
    positions = []
    for i in range(5):
        name, address, count = m.read_words(STACK + 0x18 + 12*i, 3)
        positions.append(dict(name=bytes(m.u.mem_read(name, 80)).split(b'\0',1)[0].decode(),
                              offset=hex(address-OBJECT), count=count))
    ranges = []
    for i in (8, 9, 10, 11):
        name, address, count = m.read_words(STACK + 0x18 + 12*i, 3)
        ranges.append(dict(name=bytes(m.u.mem_read(name, 80)).split(b'\0',1)[0].decode(),
                           offset=hex(address-OBJECT), count=count))
    assert {x['name']:x['offset'] for x in ranges} == {
        'CombinedManeuverScaleRange':'0x56c', 'RampScaleRange':'0x574',
        'CarsorScaleRange':'0x588', 'ComplexManeuverScaleRange':'0x57c'}
    m.words(STACK + 0x14, GOT)
    m.u.reg_write(UC_ARM_REG_R9, OBJECT)
    m.u.emu_start(BOUNDARY_BEGIN, BOUNDARY_END, count=200)
    boundaries = []
    for i in range(5):
        name, address = m.read_words(STACK + 0x28 + 8*i, 2)
        boundaries.append(dict(name=bytes(m.u.mem_read(name, 80)).split(b'\0',1)[0].decode(),
                               offset=hex(address-OBJECT)))
    assert {x['name']:x['offset'] for x in positions} == {
        'SingleManeuverPosition':'0x4a0', 'ComplexManeuverPosition':'0x4a8',
        'RoundaboutManeuverPosition':'0x4b0', 'CombinedManeuverPosition':'0x4b8',
        'RoundaboutCentrePosition':'0x4c0'}
    assert {x['name']:x['offset'] for x in boundaries} == {
        'RoundaboutDisplayRouteBoundary':'0x4d0', 'RoundaboutDisplayBoundary':'0x4ec',
        'CombinedManeuverBoundary':'0x508', 'ComplexManeuverBoundary':'0x540',
        'RampBoundary':'0x524'}
    assert all(x['count']==2 for x in positions)
    # The reviewed wrapper uses the roundabout center/display fields, not the
    # ComplexManeuver fixture selection in the earlier bounded-search verifier.
    for at, word in {0xEB38C4:0xE281100C, 0xAC5D28:0xE28C3D13}.items():
        assert elf.word(at)==word
    return dict(positions=positions, boundaries=boundaries, ranges=ranges,
                scope='Native XML descriptor setup; no parsing or complete maneuver classifier')
