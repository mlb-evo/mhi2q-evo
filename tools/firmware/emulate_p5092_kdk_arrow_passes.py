#!/usr/bin/env python3
"""Trace native KDK 3D-arrow submission and material selection locally.

Hash-pinned saved ARM, synthetic paths, mesh/list/material receivers. No PSF,
GPU or head unit. This does not prove the absence of renderer-wide shadows.
"""
import argparse
import itertools
import json
from pathlib import Path
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.emulate_p5092_kdk_input import INPUT, OBJECT, OUTPUT, PATHFINDER_SHA256
from tools.firmware.emulate_p5092_kdk_road import RoadMachine
from tools.firmware.inspect_p5092_wireless_path import SavedELF

DISPATCH = 0xAED1D0
BUILD_3D = 0xAE9748
BUILD_FLAT = 0xAE9DD4
CONFIG_USE_3D = 0xD4
CONFIG_SHADOW = 0x591
REMOVE = 0x137DA68
APPEND = 0x137D604
FACTORY = 0x137FCAC
ARRAY_COPY = 0xAAA6B4
PATH = 0xAE5620
ASSIGN_MESH = 0xAE7B8C
NEW_MESH = 0xEAC044
REUSE_MESH = 0xEAB5A8
ARRAY_DESTROY = 0xAA940C
SELECT_MATERIAL = 0x137E5F0
MATERIAL_LOOKUP = 0x84F1F8
MATERIAL_STATE = (0x855704, 0x8554AC, 0x855480, 0x855594)
ARROW_VTABLE = 0x1734578
POINT_VTABLE = 0x171F268
WORDS = {DISPATCH: 0xE590C02C, DISPATCH + 4: 0xE5DCC0D4,
         BUILD_3D: 0xE92D4FF0, 0xAE9A3C: 0xEB22589A, 0xAE9AD8: 0xEB224EC9,
         SELECT_MATERIAL: 0xE92D4030, 0x137E618: 0xE08C2002}


def check(elf):
    for at, word in WORDS.items():
        assert elf.word(at) == word, hex(at)
    assert elf.arm_bl_target(0xAE99E4) == REUSE_MESH
    assert elf.arm_bl_target(0xAE9C80) == NEW_MESH


def dispatch(elf, use_3d):
    m = RoadMachine(elf)
    m.words(OBJECT + 0x2C, INPUT)
    m.u.mem_write(INPUT + CONFIG_USE_3D, bytes([use_3d]))
    selected = []
    for at in (BUILD_3D, BUILD_FLAT):
        m.mocks[at] = lambda at=at: (selected.append(at), m.ret())
    m.execute(DISPATCH, OBJECT, OUTPUT, INPUT + 0x1000, INPUT + 0x1200)
    assert selected == [BUILD_3D if use_3d else BUILD_FLAT]
    return hex(selected[0])


def submission(elf, count, cached, shadow, has_work):
    m = RoadMachine(elf)
    scene, properties, context = OUTPUT, INPUT + 0x1000, INPUT + 0x1200
    points = INPUT + 0x900
    m.words(OBJECT + 0x2C, INPUT)
    m.words(OBJECT + 0x30, 0)
    m.words(OBJECT + 0x70, int(has_work))
    m.words(OBJECT + 0x94, OUTPUT + 0x900 if cached else 0)
    m.floats(OBJECT + 0x3C, 1)
    m.floats(INPUT + 4, 1)
    m.u.mem_write(INPUT + CONFIG_USE_3D, b'\1')
    m.u.mem_write(INPUT + CONFIG_SHADOW, bytes([shadow]))
    for off, value in ((0xA8, 12), (0xB8, 24), (0xBC, 42), (0xC0, 4), (0xD0, 1)):
        m.floats(INPUT + off, value)
    m.floats(points, *(v for i in range(count) for v in (float(i * 100), float(i * 50), 0.0)))
    events = []
    shadow_reads = []
    from unicorn import UC_HOOK_MEM_READ

    def read_memory(uc, access, address, size, value, data):
        if address <= INPUT + CONFIG_SHADOW < address + size:
            shadow_reads.append(address)

    m.u.hook_add(UC_HOOK_MEM_READ, read_memory)

    def path():
        _, target, _, _ = m.args()
        m.words(target + 8, points, count, count)
        m.ret()

    def assign():
        target, value, _, _ = m.args()
        m.words(target, value)
        m.ret(target)

    def mesh(kind):
        _, params, _, _ = m.args()
        dimensions = list(struct.unpack('<5f', m.u.mem_read(params + 0x2C, 20)))
        assert dimensions == [24, 42, 12, 4, 1]
        assert m.u.mem_read(params + 0x40, 1) == b'\1'
        events.append(dict(event=kind, dimensions=dimensions))
        m.ret()

    def factory():
        target, received_context, received_properties, mesh_pointer = m.args()
        assert received_context == context and received_properties == properties and mesh_pointer
        events.append(dict(event='arrow_renderable'))
        m.words(target, OUTPUT + 0x800, 0)
        m.ret(target)

    def append():
        received_scene, pointer, _, _ = m.args()
        assert received_scene == scene and m.read_words(pointer, 2) == (OUTPUT + 0x800, 0)
        events.append(dict(event='append'))
        m.ret()

    def remove():
        assert m.args()[0] == scene
        events.append(dict(event='remove_previous'))
        m.ret()

    m.mocks.update({REMOVE: remove, ARRAY_COPY: lambda: m.ret(), PATH: path,
                    NEW_MESH: lambda: mesh('new_mesh'),
                    REUSE_MESH: lambda: mesh('reuse_mesh'), ASSIGN_MESH: assign,
                    FACTORY: factory, APPEND: append, ARRAY_DESTROY: lambda: m.ret()})
    point_method = m.read_words(POINT_VTABLE + 12, 1)[0]
    m.mocks[point_method] = lambda: m.ret()
    # Trap the known shared-map planar-shadow constructor: it must not execute.
    def unexpected_shadow():
        raise AssertionError('Shared-map planar-shadow constructor called')

    m.mocks[0x136F724] = unexpected_shadow
    m.execute(DISPATCH, OBJECT, scene, context, properties)
    expected = ['remove_previous']
    if has_work and count >= 2:
        expected += ['reuse_mesh' if cached else 'new_mesh', 'arrow_renderable', 'append']
    assert [e['event'] for e in events] == expected
    assert not shadow_reads
    return events


def material(elf):
    m = RoadMachine(elf)
    material_pointer = INPUT + 0x6000
    events = []

    def lookup():
        target, _, name, _ = m.args()
        name = bytes(m.u.mem_read(name, 32)).split(b'\0', 1)[0].decode('ascii')
        assert name == 'ColorSpecular'
        events.append(dict(event='material', name=name))
        m.words(target, material_pointer)
        m.words(material_pointer + 4, 4)
        m.ret(target)

    def state(at):
        pointer, *args = m.args()
        assert pointer == material_pointer
        events.append(dict(event='state', receiver=hex(at), arguments=args[:2] if at == MATERIAL_STATE[0] else args[:1]))
        m.ret()

    m.mocks[MATERIAL_LOOKUP] = lookup
    for at in MATERIAL_STATE:
        m.mocks[at] = lambda at=at: state(at)
    m.execute(SELECT_MATERIAL, OBJECT, INPUT)
    assert m.read_words(OBJECT + 0x1E8, 1) == (material_pointer,)
    assert [e['event'] for e in events] == ['material'] + ['state'] * 4
    assert [e['arguments'] for e in events[1:]] == [[7, 9], [1], [1], [1]]
    assert m.read_words(ARROW_VTABLE + 8, 1) == (0x137E338,)
    return events


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('pathfinder', type=Path)
    args = parser.parse_args()
    elf = SavedELF(args.pathfinder, PATHFINDER_SHA256)
    check(elf)
    records = []
    for count, cached, has_work in itertools.product((0, 1, 2, 3, 8), (False, True), (False, True)):
        off = submission(elf, count, cached, 0, has_work)
        on = submission(elf, count, cached, 1, has_work)
        assert off == on
        records.append(dict(points=count, cached=cached, has_work=has_work,
                            shadow_off_equals_on=True, shadow_config_reads=0, events=on))
    print(json.dumps(dict(dispatch=[dispatch(elf, i) for i in (0, 1)],
                          submissions=records, material=material(elf),
                          scope='KDK arrow submission and material only; synthetic paths/mesh/list receivers; no GPU or renderer-wide shadow proof'), indent=2))


if __name__ == '__main__':
    main()
