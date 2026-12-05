#!/usr/bin/env python3
"""Execute the stock ExitView scene build for an identifier, end to end.

The chain is the stock one behind the ExitView set-identifier slot
(0x137A37C): the identifier is decoded and prepared by the actual model code
(0x136AAC8, via emulate_p5092_exit_identifier), the axes are rebuilt
(0x13795F8) and the view is armed (0x136FF64); the geometry slot 0x1376524
then builds every road, marking and arrow mesh. The saved EVX is loaded
through the stock element parsers (emulate_p5092_exit_config), so every
setting, including bools, colors and visibilities, is the stock value.

The object is not run through its constructor; its two axis collections are
initialized as the constructor does (0x137B51C). The ArrowMesh constructor
is a receiver that records each 3D arrow's inputs (route body, tip and
dimensions); with the saved EVX (ArrowUse3DArrow) the stock build draws an
arrow only on recommended lanes. Meshes are read from the builders that
0x136E3D4 stores in the object's slots (+636..+700); their texture
coordinates are accumulated along each road collection, as the stock strip
passes do. Bifurcations are laid out by the stock axis rebuild. Single
maneuvers only (one leg). Local saved firmware; no HU, GPU or live admission.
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
from tools.firmware.emulate_p5092_exit_identifier import (
    run as decode, OBJECT, MODEL_OFFSET, DESCRIPTOR_OFFSET, NATIVE_SUCCESS)
from tools.firmware.emulate_p5092_exit_axis_layout import (
    apply_config, PATHFINDER_SHA256, COLLECTION_INIT)
from tools.firmware.emulate_p5092_exit_single_scene import ARROW_MESH
from tools.firmware.emulate_p5092_exit_center import number, XML_SHA256
from tools.firmware.emulate_p5092_kdk_input import INPUT
from tools.firmware import emulate_p5092_exit_config as config

REBUILD_AXES, ARM_VIEW, BUILD_GEOMETRY = 0x13795F8, 0x136FF64, 0x1376524
STAGE_CENTER, STAGES = 0x136DF38, 5
ARRAY_DESTRUCTOR = 0xAA940C  # temporary binder arrays, as in the single-scene emulator
COLLECTIONS = (0xA4, 0x14C)
VIEW_STATE, VIEW_ARMED = 160, 1
# Mesh builder slots filled by 0x136E3D4, named by the stock pass that draws
# into them in 0x1376524: strip kind 0 (0x136DBEC), kinds 7 and 6 (0x136DB34),
# kinds 1-4 and 8 (0x13FFA3C), the guard-rail pass 0x13FF38C (GuardRails),
# the border pass 0x13FF51C, and the event markings of 0x137566C: ramp
# (RampMarkings, cfg+1428) for events 4 and 5, triangle (TriangleMarkings)
# for the others. Kinds 9 and 10 have no confirmed meaning and keep their
# numbers. Other slots are listed by offset.
SLOT_FIRST, SLOT_LAST = 636, 700
SLOTS = {636: 'road', 640: 'road_kinds_1_4_8', 644: 'guard_rail', 676: 'border',
         680: 'between_marking', 684: 'strip_kind_10', 688: 'ramp_marking',
         692: 'triangle_marking', 700: 'strip_kind_9'}
# Mesh builder vectors: indices (u16), positions (xyz), texture coordinates (uv).
MESH_INDICES, MESH_POSITIONS, MESH_UVS = 0x28, 0x48, 0x80
MAX_FLOATS = 1 << 16


def _mesh(m, builder):
    result = {}
    for key, offset, stride in (('positions', MESH_POSITIONS, 3), ('uvs', MESH_UVS, 2)):
        pointer, count = m.read_words(builder + offset, 2)
        if count % stride or count > MAX_FLOATS:
            raise ValueError('Malformed mesh vector')
        result[key] = [list(p) for p in struct.iter_unpack(
            '<' + 'f' * stride, m.u.mem_read(pointer, count * 4))] if count else []
    pointer, count = m.read_words(builder + MESH_INDICES, 2)
    if count > MAX_FLOATS:
        raise ValueError('Malformed index vector')
    result['indices'] = list(struct.unpack(
        '<' + 'H' * count, m.u.mem_read(pointer, count * 2))) if count else []
    return result


def run(elf, root, identifier):
    """Returns the decoded rows and the stock scene, or only the decoder
    result when the identifier does not decode."""
    from unicorn import UC_HOOK_MEM_WRITE
    out = {}

    def scene(m, result):
        if result != NATIVE_SUCCESS:
            return result
        if m.read_words(OBJECT + MODEL_OFFSET + DESCRIPTOR_OFFSET, 1)[0]:
            raise ValueError('Linked maneuvers are not supported')
        apply_config(m, {}, {'AnglesExit': _element(root, 'AnglesExit'),
                             'AnglesBifurcation': _element(root, 'AnglesBifurcation')})
        config.load(m, root, INPUT)
        for offset in COLLECTIONS:
            m.execute(COLLECTION_INIT, OBJECT + offset)
        m.execute(REBUILD_AXES, OBJECT)
        m.execute(ARM_VIEW, OBJECT)
        if m.read_words(OBJECT + VIEW_STATE, 1)[0] != VIEW_ARMED:
            raise ValueError('ExitView was not armed')
        builders, arrows = {}, []

        def slot_write(u, access, address, size, value, data):
            if value and (address - OBJECT) not in builders:
                builders[address - OBJECT] = value

        def capture():
            params = m.args()[1]
            pointer, count = m.read_words(params + 8, 2)
            arrows.append(dict(
                body=[list(p) for p in struct.iter_unpack('<fff', m.u.mem_read(pointer, count * 12))],
                tip=list(struct.unpack('<fff', m.u.mem_read(params + 0x20, 12))),
                width=number(m.read_words(params + 0x34, 1)[0]),
                head_width=number(m.read_words(params + 0x2c, 1)[0]),
                height=number(m.read_words(params + 0x38, 1)[0]),
                bevel=number(m.read_words(params + 0x3c, 1)[0])))
            m.ret()

        hook = m.u.hook_add(UC_HOOK_MEM_WRITE, slot_write, begin=OBJECT + SLOT_FIRST,
                            end=OBJECT + SLOT_LAST + 3)
        m.mocks[ARROW_MESH] = capture
        m.mocks[ARRAY_DESTRUCTOR] = lambda: m.ret()
        m.execute(BUILD_GEOMETRY, OBJECT, 0)
        m.u.hook_del(hook)
        del m.mocks[ARROW_MESH]
        meshes = {}
        for offset in sorted(builders):
            mesh = _mesh(m, builders[offset])
            if mesh['positions']:
                meshes[SLOTS.get(offset, str(offset))] = mesh
        centers = []
        for stage in range(STAGES):
            m.execute(STAGE_CENTER, OBJECT, 0, stage)
            centers.append(number(m.u.reg_read(m.regs[0])))
        out.update(meshes=meshes, arrows=arrows, centers=centers)
        return result

    state = decode(elf, identifier, full=True, after=scene)
    row = dict(identifier=identifier, result=state['result'])
    if state['result'] == NATIVE_SUCCESS:
        row.update(prepared=state['prepared'][0], **out)
    return row


def _element(root, name):
    for element in root:
        if element.attrib.get('name') == name:
            return element
    raise ValueError('EVX element missing: ' + name)


def evx(path):
    data = Path(path).read_bytes()
    if hashlib.sha256(data).hexdigest() != XML_SHA256:
        raise ValueError('Changed saved EVX')
    return ET.fromstring(data)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('library', type=Path)
    p.add_argument('evx', type=Path)
    p.add_argument('identifiers', nargs='+')
    args = p.parse_args()
    elf = SavedELF(args.library, PATHFINDER_SHA256)
    root = evx(args.evx)
    for identifier in args.identifiers:
        print(json.dumps(run(elf, root, identifier)))


if __name__ == '__main__':
    main()
