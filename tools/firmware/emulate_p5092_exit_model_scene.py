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
passes do. Each strip object (segment, edge offsets, band vector) and each
strip and border pass over it are recorded as well. Bifurcations are laid out
by the stock axis rebuild. Linked maneuvers (two legs) are built too: the
rebuild stores the second leg's branches in a second vector after the first
leg's. The fixture output
is tests/exit_model_scene_native.h. Local saved firmware; no HU, GPU or live
admission.
"""
import argparse
import hashlib
import json
import multiprocessing
from pathlib import Path
import struct
import sys
import xml.etree.ElementTree as ET

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.emulate_p5092_exit_identifier import (
    run as decode, OBJECT, NATIVE_SUCCESS)
from tools.firmware.emulate_p5092_exit_axis_layout import (
    apply_config, rows as segments, PATHFINDER_SHA256, COLLECTION_INIT)
from tools.firmware.emulate_p5092_exit_center import number, XML_SHA256
from tools.firmware.emulate_p5092_kdk_input import INPUT, OUTPUT
from tools.firmware import emulate_p5092_exit_config as config
from tools.firmware import emulate_p5092_kdk_geometry as geometry

# A linked scene builds about twice the meshes of a single one; the shared
# default budget stops it in the geometry slot.
geometry.MAX_STEPS = 20_000_000

# ArrowMesh builder 0xEAC044, called by the 3D arrow branch of 13737AC. Its
# input flag selects the 3D arrow with a head (0xEAAFB8) or the shaft alone
# (0xEAA070), which the first leg's route into a linked maneuver takes.
ARROW_MESH = 0xEAC044

REBUILD_AXES, ARM_VIEW, BUILD_GEOMETRY = 0x13795F8, 0x136FF64, 0x1376524
STAGE_CENTER, STAGES = 0x136DF38, 5
# Camera slot (vtable[4]): (object, out, t, mode). The ExitView build task
# 0x137DE6C evaluates it once, with t = 0 and mode 2, before rendering the
# scene; out+28 is the eye and out+40 the target.
CAMERA_EVAL, CAMERA_MODE_STILL = 0x136E1F8, 2
CAMERA_EYE, CAMERA_TARGET = 28, 40
# Strip passes of 0x1376524: one kind of one strip object (mesh, UV offset),
# and the two border strips of one strip object.
STRIP_PASS, BORDER_PASS = 0x13FF674, 0x13FF51C
# Strip object: an axis segment (start, end, depth, control points) with a
# band vector of (start width, end width, kind) and the upper edge offsets.
STRIP_START, STRIP_END, STRIP_DEPTH, STRIP_CONTROL1, STRIP_CONTROL2 = 4, 16, 28, 32, 44
STRIP_BANDS, STRIP_BAND_BYTES, STRIP_EDGES = 0x40, 12, 0x58
MAX_BANDS = 64
# Axis collections the strips are produced from (1370CEC): the prefix and a
# vector of branch collections, each with its leg and inclusive row range.
# The rebuild fills the first leg's branches (the linked one as the second
# leg's entrance) into BRANCH_VECTOR and the second leg's into LINKED_VECTOR.
PREFIX_COLLECTION, BRANCH_VECTOR, LINKED_VECTOR, BRANCH_BYTES = 0x14C, 0x184, 0x190, 0x38
COLLECTION_LEG, COLLECTION_FIRST_ROW, COLLECTION_LAST_ROW = 40, 44, 48
ROAD_KIND, MARKING_KIND = 0, 7  # first kinds of the road and marking passes
ARRAY_DESTRUCTOR = 0xAA940C  # temporary binder arrays, as in the single-scene emulator
COLLECTIONS = (0xA4, 0x14C)
VIEW_STATE, VIEW_ARMED = 160, 1
# Mesh builder slots filled by 0x136E3D4, named by the stock pass that draws
# into them in 0x1376524: strip kinds 0 and 9 (0x136DBEC), kinds 7, 6 and 10 (0x136DB34),
# kinds 1-4 and 8 (0x13FFA3C), the guard-rail pass 0x13FF38C (GuardRails),
# the border pass 0x13FF51C, and the event markings of 0x137566C: ramp
# (RampMarkings, cfg+1428) for events 4 and 5, triangle (TriangleMarkings)
# for the others. Kind 9 uses HOVLanePatternLength; kind 10 has no confirmed
# meaning and keeps its number. Other slots are listed by offset.
SLOT_FIRST, SLOT_LAST = 636, 700
SLOTS = {636: 'road', 640: 'road_kinds_1_4_8', 644: 'guard_rail', 676: 'border',
         680: 'between_marking', 684: 'strip_kind_10', 688: 'ramp_marking',
         692: 'triangle_marking', 700: 'hov_lane'}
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
    from unicorn import UC_HOOK_CODE, UC_HOOK_MEM_WRITE
    out = {}

    def scene(m, result):
        if result != NATIVE_SUCCESS:
            return result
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
        begin, end = m.read_words(OBJECT + BRANCH_VECTOR, 2)
        linked_begin, linked_end = m.read_words(OBJECT + LINKED_VECTOR, 2)
        collections = []
        for address in [OBJECT + PREFIX_COLLECTION, *range(begin, end, BRANCH_BYTES),
                        *range(linked_begin, linked_end, BRANCH_BYTES)]:
            leg, first, last = m.read_words(address + COLLECTION_LEG, 3)
            collections.append(dict(leg=leg, first=first, last=last,
                                    segments=segments(m, address)))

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
                bevel=number(m.read_words(params + 0x3c, 1)[0]),
                head=m.u.mem_read(params + geometry.PARAM_USE_3D, 1)[0]))
            m.ret()

        strips, passes = {}, []

        def strip_object(address):
            if address not in strips:
                point = lambda offset: list(struct.unpack('<3f', m.u.mem_read(address + offset, 12)))
                pointer, count = m.read_words(address + STRIP_BANDS, 2)
                if count > MAX_BANDS:
                    raise ValueError('Malformed strip bands')
                bands = [list(struct.unpack('<ffI', m.u.mem_read(pointer + i * STRIP_BAND_BYTES,
                                                                  STRIP_BAND_BYTES)))
                         for i in range(count)]
                strips[address] = dict(
                    index=len(strips),
                    curve=[point(STRIP_START), point(STRIP_CONTROL1), point(STRIP_CONTROL2),
                           point(STRIP_END)],
                    depth=m.read_words(address + STRIP_DEPTH, 1)[0],
                    edges=list(struct.unpack('<2f', m.u.mem_read(address + STRIP_EDGES, 8))),
                    bands=[dict(start=a, end=b, kind=k) for a, b, k in bands])
            return strips[address]['index']

        def slot_of(mesh):
            for offset, builder in builders.items():
                if builder == mesh:
                    return SLOTS.get(offset, str(offset))
            raise ValueError('Strip pass into an unknown mesh')

        def pass_entry(u, address, size, data):
            strip, second, mesh, fourth = m.args()
            if address == STRIP_PASS:
                passes.append(dict(strip=strip_object(strip), kind=second, slot=slot_of(mesh),
                                   uv=number(fourth)))
            else:
                passes.append(dict(strip=strip_object(strip), kind='border',
                                   slot=slot_of(second)))

        hooks = [m.u.hook_add(UC_HOOK_CODE, pass_entry, begin=a, end=a)
                 for a in (STRIP_PASS, BORDER_PASS)]
        hook = m.u.hook_add(UC_HOOK_MEM_WRITE, slot_write, begin=OBJECT + SLOT_FIRST,
                            end=OBJECT + SLOT_LAST + 3)
        m.mocks[ARROW_MESH] = capture
        m.mocks[ARRAY_DESTRUCTOR] = lambda: m.ret()
        m.execute(BUILD_GEOMETRY, OBJECT, 0)
        m.u.hook_del(hook)
        for h in hooks:
            m.u.hook_del(h)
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
        m.execute(CAMERA_EVAL, OBJECT, OUTPUT, 0, CAMERA_MODE_STILL)
        camera = [number(w) for w in m.read_words(OUTPUT + CAMERA_EYE, 6)]
        out.update(meshes=meshes, arrows=arrows, centers=centers, collections=collections,
                   eye=camera[:3], target=camera[3:],
                   strips=sorted(strips.values(), key=lambda x: x['index']), passes=passes)
        return result

    state = decode(elf, identifier, full=True, after=scene)
    row = dict(identifier=identifier, result=state['result'])
    if state['result'] == NATIVE_SUCCESS:
        row.update(prepared=state['prepared'][0], **out)
    return row


def _groups(row):
    """Strip groups in drawing order: the prefix, then each branch. The road
    pass of a group runs before its marking pass (0x136DBEC, 0x136DB34)."""
    groups, marked = [], True
    for item in row['passes']:
        if item['kind'] == ROAD_KIND:
            if marked:
                groups.append(0)
                marked = False
            groups[-1] += 1
        elif item['kind'] == MARKING_KIND:
            marked = True
    return groups


def _float(value):
    text = format(value, '.9g')
    return text + ('f' if any(c in text for c in '.en') else '.f')


def _floats(values):
    return '{' + ', '.join(map(_float, values)) + '}'


def fixture(rows):
    """C fixture of complete native scenes: strip objects, slot meshes in flat
    arrays, 3D arrow inputs, stage centers and the still camera."""
    slots = [SLOTS[o] for o in sorted(SLOTS)]
    positions, uvs, indices, points, scenes = [], [], [], [], []
    for row in rows:
        meshes = []
        for slot in slots:
            mesh = row['meshes'].get(slot, dict(positions=[], uvs=[], indices=[]))
            meshes.append('{%d, %d, %d, %d}' % (len(positions), len(mesh['positions']),
                                                len(indices), len(mesh['indices'])))
            positions += mesh['positions']
            uvs += mesh['uvs']
            indices += mesh['indices']
        strips = []
        for strip in row['strips']:
            strips.append('{{%s}, %d, %s, %d, {%s}}' % (
                ', '.join(_floats(p) for p in strip['curve']), strip['depth'],
                _floats(strip['edges']), len(strip['bands']),
                ', '.join('{%s, %s, %d}' % (_float(b['start']), _float(b['end']), b['kind'])
                          for b in strip['bands'])))
        arrows = []
        for arrow in row['arrows']:
            arrows.append('{%d, %d, %s, %s, %s, %s, %s, %d}' % (
                len(points), len(arrow['body']), _floats(arrow['tip']),
                *(_float(arrow[k]) for k in ('width', 'head_width', 'height', 'bevel')),
                arrow['head']))
            points += arrow['body']
        collections = []
        for c in row['collections']:
            collections.append('{%d, %d, %d, %d, {%s}}' % (
                c['leg'], c['first'], c['last'], len(c['segments']), ', '.join(
                    '{{%s}, %s, %d, %d, %d, %d}' % (
                        ', '.join(_floats(p) for p in g['points']), _float(g['nominal_length']),
                        g['depth'], g['source_mark'], g['stage'][0], g['stage'][1])
                    for g in c['segments'])))
        groups = _groups(row)
        scenes.append('    {"%s", %d, {\n      %s}, %d, %d, {%s}, {\n      %s}, {%s}, %d, {%s}, %s, %s, %s},' % (
            row['identifier'], len(collections), ',\n      '.join(collections),
            len(row['strips']), len(groups), ', '.join(map(str, groups)),
            ',\n      '.join(strips), ', '.join(meshes), len(arrows), ', '.join(arrows),
            _floats(row['centers']), _floats(row['eye']), _floats(row['target'])))
    limits = dict(strips=max(len(r['strips']) for r in rows),
                  bands=max(len(s['bands']) for r in rows for s in r['strips']),
                  arrows=max(len(r['arrows']) for r in rows), groups=max(len(_groups(r)) for r in rows))
    lines = ['/* Complete native ExitView scenes from the stock build chain; generated by',
             ' * emulate_p5092_exit_model_scene.py. Pathfinder SHA256',
             ' * ' + PATHFINDER_SHA256 + ', EVX SHA256',
             ' * ' + XML_SHA256 + '.',
             ' * Numeric outputs of saved-library execution, never a production data model. */',
             'enum {',
             '    NATIVE_MODEL_SLOTS = %d, NATIVE_MODEL_STRIPS = %d, NATIVE_MODEL_BANDS = %d,' % (
                 len(slots), limits['strips'], limits['bands']),
             '    NATIVE_MODEL_ARROWS = %d, NATIVE_MODEL_GROUPS = %d, NATIVE_MODEL_STAGES = %d,' % (
                 limits['arrows'], limits['groups'], STAGES),
             '    NATIVE_MODEL_SEGMENTS = %d' % max(len(c['segments']) for r in rows
                                                     for c in r['collections']),
             '};',
             '/* Slot order: ' + ', '.join(slots) + '. */',
             'typedef struct {',
             '    const char *identifier;',
             '    unsigned collection_count;',
             '    struct {',
             '        unsigned leg, first_row, last_row, segment_count;',
             '        struct {',
             '            float curve[4][3], nominal_length;',
             '            unsigned depth, mark, stage_begin, stage_end;',
             '        } segments[NATIVE_MODEL_SEGMENTS];',
             '    } collections[NATIVE_MODEL_GROUPS];',
             '    unsigned strip_count, group_count, groups[NATIVE_MODEL_GROUPS];',
             '    struct {',
             '        float curve[4][3];',
             '        unsigned depth;',
             '        float edges[2];',
             '        unsigned band_count;',
             '        struct {',
             '            float start, end;',
             '            unsigned kind;',
             '        } bands[NATIVE_MODEL_BANDS];',
             '    } strips[NATIVE_MODEL_STRIPS];',
             '    struct {',
             '        unsigned vertex, vertex_count, index, index_count;',
             '    } meshes[NATIVE_MODEL_SLOTS];',
             '    unsigned arrow_count;',
             '    struct {',
             '        unsigned point, point_count;',
             '        float tip[3], width, head_width, height, bevel;',
             '        unsigned head; /* ArrowMesh 3D flag: 0 for the shaft alone */',
             '    } arrows[NATIVE_MODEL_ARROWS];',
             '    float centers[NATIVE_MODEL_STAGES];',
             '    float eye[3], target[3]; /* still camera: CAMERA_EVAL at t = 0, mode 2 */',
             '} native_model_scene_t;',
             'static const float native_model_positions[][3] = {']
    lines += ['    ' + _floats(p) + ',' for p in positions]
    lines += ['};', 'static const float native_model_uvs[][2] = {']
    lines += ['    ' + _floats(p) + ',' for p in uvs]
    lines += ['};', 'static const unsigned short native_model_indices[] = {']
    lines += ['    ' + ', '.join(map(str, indices[i:i + 24])) + ',' for i in range(0, len(indices), 24)]
    lines += ['};', 'static const float native_model_arrow_points[][3] = {']
    lines += ['    ' + _floats(p) + ',' for p in points]
    lines += ['};', 'static const native_model_scene_t native_model_scenes[] = {']
    lines += scenes
    lines += ['};', '']
    return '\n'.join(lines)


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


def _worker(job):
    library, path, identifier = job
    return run(SavedELF(library, PATHFINDER_SHA256), evx(path), identifier)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('library', type=Path)
    p.add_argument('evx', type=Path)
    p.add_argument('report', type=Path)
    p.add_argument('fixture', type=Path)
    p.add_argument('identifiers', nargs='+')
    args = p.parse_args()
    SavedELF(args.library, PATHFINDER_SHA256)
    evx(args.evx)
    with multiprocessing.Pool() as pool:
        rows = pool.map(_worker, [(args.library, args.evx, i) for i in args.identifiers])
    failed = [r['identifier'] for r in rows if r['result'] != NATIVE_SUCCESS]
    if failed:
        raise SystemExit('Identifiers not decoded: ' + ' '.join(failed))
    args.report.write_text(json.dumps(dict(library_sha256=PATHFINDER_SHA256, scenes=rows)) + '\n')
    args.fixture.write_text(fixture(rows))
    print('Native ExitView scenes:', len(rows))


if __name__ == '__main__':
    main()
