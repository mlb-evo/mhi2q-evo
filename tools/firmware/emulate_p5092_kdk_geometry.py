#!/usr/bin/env python3
"""Execute saved P5092 arrow mesh ARM on synthetic axes; export native geometry.

Local Unicorn only: no HU access, stock process injection, PSF or GL execution.
The C runtime, trace gate, unused strings and ABI divide are explicit mocks.
The constructor, offsetting, triangulation and normal generation run natively
inside the emulator. A synthetic Z-up plane normal supplies runtime global state.
"""

import argparse
from collections import Counter
import json
import math
from pathlib import Path
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.emulate_p5092_kdk_input import Machine, PATHFINDER_SHA256, STACK, STOP, OBJECT, INPUT
from tools.firmware.inspect_p5092_stock_rgi import geometry_profile

# Hash-pinned ELF VA / local ABI; none of these are installed or network values.
CONSTRUCTOR = 0xEAC044
BUILD_3D = 0xEAAFB8
BUILD_RETURN = 0xEAB01C
HEAD_CROSS_SECTION = 0xEA8B00
OFFSET_AXIS = 0xEA56CC
BUILD_OUTLINE = 0xEAA4D0
TRIANGULATE = 0xEA6C30
PLT_START, PLT_END = 0x6E9B8, 0x708B0
PLANE_NORMAL = 0x1755814
POINT_ARRAY_VTABLE = 0x171F268
NEW = 0x6ECFC
DELETE = 0x6F248
MEMCPY = 0x6EC78
MEMMOVE = 0x6F6EC
MEMSET = 0x70238
SQRTF = 0x6F11C
FABSF = 0x6EE40
ACOSF = 0x7028C
FSIN = 0x6F800
STRING_INIT = 0x6FADC
STRING_CLEAR = 0x6EBD0
TRACE_ACTIVE = 0x70658
IDIVMOD = 0x702E0
HEAP_START, HEAP_BYTES = 0x2020000, 0x200000
MAX_STEPS = 2000000
MAX_ARRAY_ITEMS = 20000
WORD_MASK = 0xFFFFFFFF
POINT_BYTES = struct.calcsize('<fff')
INDEX_BYTES = struct.calcsize('<H')
PARAM_HEAD_TIP = 0x20
PARAM_HEAD_WIDTH = 0x2C
PARAM_HEAD_LENGTH = 0x30
PARAM_SHAFT_WIDTH = 0x34
PARAM_HEIGHT = 0x38
PARAM_BEVEL = 0x3C
PARAM_USE_3D = 0x40
POSITION_VECTOR = 0
NORMAL_VECTOR = 0xC
INDEX_VECTOR = 0x18
CONTOUR_OFFSETS = tuple(range(0x28, 0x188, 0x20))
PINNED_WORDS = {
    0xEAC044: 0xE92D4FF0,
    0xEAB408: 0xEBFFFEEA,  # 3D branch call
    0xEAB42C: 0xEBFFFB0F,  # separate flat branch
    0xEAA4D0: 0xEEFE7A00,  # width * -0.5
    0xEAA50C: 0xEEF67A00,  # width * +0.5
    0xEAA508: 0xEBFFEC6F,
    0xEAA524: 0xEBFFEC68,
    0xEA8B14: 0xEDD68A09,  # tip y
    0xEA8B74: 0xEDD67A0B,  # head width
    0xEA8C04: 0xEE487A0B,
    0xEAC63C: 0xE590204C,  # vertex scalar count / 3
    0xEAC690: 0xE5904048,  # vertex storage
    0xEAC7DC: 0xE59040A0,  # normal scalar count / 3
}


def signed(value):
    return struct.unpack('<i', struct.pack('<I', value))[0]


def check_image(elf):
    for address, expected in PINNED_WORDS.items():
        if elf.word(address) != expected:
            raise ValueError('Changed geometry instruction at %#x' % address)
    assert elf.arm_bl_target(0xEAB408) == BUILD_3D
    assert elf.arm_bl_target(0xEAA508) == OFFSET_AXIS
    assert elf.arm_bl_target(0xEAA524) == OFFSET_AXIS


class GeometryMachine(Machine):
    def __init__(self, elf):
        super().__init__(elf)
        from unicorn import UC_HOOK_CODE
        from unicorn.arm_const import UC_ARM_REG_C1_C0_2, UC_ARM_REG_FPEXC
        self.u.mem_map(HEAP_START, HEAP_BYTES)
        self.heap = HEAP_START
        self.steps = 0
        self.entries = Counter()
        self.build_result = None
        self.u.reg_write(UC_ARM_REG_C1_C0_2, 0xF00000)
        self.u.reg_write(UC_ARM_REG_FPEXC, 0x40000000)
        self.floats(PLANE_NORMAL, 0, 0, 1)
        self.mocks.update({
            NEW: self.allocate, DELETE: lambda: self.ret(0),
            MEMCPY: self.copy, MEMMOVE: self.copy, MEMSET: self.fill,
            SQRTF: lambda: self.unary(math.sqrt), FABSF: lambda: self.unary(abs),
            ACOSF: lambda: self.unary(math.acos), FSIN: self.sine,
            STRING_INIT: lambda: self.ret(0), STRING_CLEAR: lambda: self.ret(0),
            TRACE_ACTIVE: lambda: self.ret(0), IDIVMOD: self.divide,
        })
        self.u.hook_add(UC_HOOK_CODE, self.audit)

    def floats(self, address, *values):
        self.u.mem_write(address, struct.pack('<' + 'f' * len(values), *values))

    def allocate(self):
        size = self.args()[0]
        aligned = max(16, (size + 15) & ~15)
        if size > HEAP_BYTES or self.heap + aligned > HEAP_START + HEAP_BYTES:
            raise ValueError('Synthetic heap limit')
        address = self.heap
        self.heap += aligned
        self.ret(address)

    def copy(self):
        target, source, size, _ = self.args()
        if size > HEAP_BYTES:
            raise ValueError('Copy limit')
        self.u.mem_write(target, bytes(self.u.mem_read(source, size)))
        self.ret(target)

    def fill(self):
        target, value, size, _ = self.args()
        if size > HEAP_BYTES:
            raise ValueError('Fill limit')
        self.u.mem_write(target, bytes([value & 0xFF]) * size)
        self.ret(target)

    def unary(self, function):
        value = struct.unpack('<f', struct.pack('<I', self.args()[0]))[0]
        try:
            result = function(value)
        except ValueError:
            result = float('nan')  # Standard domain failure, never clamp geometry.
        self.ret(struct.unpack('<I', struct.pack('<f', result))[0])

    def sine(self):
        if self.args()[1] != 0:
            raise ValueError('Unsupported _FSin quadrant argument')
        self.unary(math.sin)

    def divide(self):
        a, b = map(signed, self.args()[:2])
        if not b:
            raise ValueError('ABI divide by zero')
        quotient = (abs(a) // abs(b)) * (-1 if (a < 0) != (b < 0) else 1)
        self.u.reg_write(self.regs[1], (a - quotient * b) & WORD_MASK)
        self.ret(quotient & WORD_MASK)

    def audit(self, uc, address, size, unused):
        self.steps += 1
        if PLT_START <= address < PLT_END and address not in self.mocks:
            raise ValueError('Unmocked firmware import at %#x' % address)
        if address < PLT_START:
            raise ValueError('Unexpected code below text at %#x' % address)
        if address in (CONSTRUCTOR, BUILD_3D, BUILD_OUTLINE, OFFSET_AXIS, TRIANGULATE):
            self.entries[hex(address)] += 1
        if address == BUILD_RETURN:
            self.build_result = self.u.reg_read(self.regs[0])

    def point_array(self, address, points):
        self.words(address, POINT_ARRAY_VTABLE, address + 0x18, 0, 0, 0, 0, 0, 0xBF800000)
        if points:
            self.u.reg_write(self.regs[0], len(points) * POINT_BYTES)
            self.allocate()
            storage = self.u.reg_read(self.regs[0])
            for index, point in enumerate(points):
                self.floats(storage + index * POINT_BYTES, *point)
            self.words(address + 8, storage, len(points), len(points), 0)

    def execute(self, address, *args):
        self.u.reg_write(self.sp, STACK)
        self.u.reg_write(self.lr, STOP)
        for reg, value in zip(self.regs, args):
            self.u.reg_write(reg, value)
        self.u.emu_start(address, STOP, count=MAX_STEPS)
        if self.u.reg_read(self.pc) != STOP:
            raise ValueError('Geometry instruction budget exceeded')

    def vector(self, offset, stride):
        start, end, capacity = self.read_words(OBJECT + offset, 3)
        if not start <= end <= capacity or (end - start) % stride or (end - start) // stride > MAX_ARRAY_ITEMS:
            raise ValueError('Invalid native output vector')
        return bytes(self.u.mem_read(start, end - start)) if end != start else b''


def build(elf, axis, tip, parameters):
    machine = GeometryMachine(elf)
    machine.point_array(INPUT, axis)
    machine.floats(INPUT + PARAM_HEAD_TIP, *tip)
    for offset, key in ((PARAM_HEAD_WIDTH, 'ArrowHeadWidth'), (PARAM_HEAD_LENGTH, 'ArrowHeadLength'),
                        (PARAM_SHAFT_WIDTH, 'ArrowLineWidth'), (PARAM_HEIGHT, 'ArrowHeight'),
                        (PARAM_BEVEL, 'ArrowBevelRadius')):
        machine.floats(INPUT + offset, parameters[key])
    machine.u.mem_write(INPUT + PARAM_USE_3D, b'\1')
    machine.execute(CONSTRUCTOR, OBJECT, INPUT)
    if machine.build_result != 1:
        raise ValueError('Native 3D builder rejected fixture')
    vertices = list(struct.iter_unpack('<fff', machine.vector(POSITION_VECTOR, POINT_BYTES)))
    normals = list(struct.iter_unpack('<fff', machine.vector(NORMAL_VECTOR, POINT_BYTES)))
    raw_indices = machine.vector(INDEX_VECTOR, INDEX_BYTES)
    indices = struct.unpack('<' + 'H' * (len(raw_indices) // INDEX_BYTES), raw_indices)
    if not vertices or len(normals) != len(vertices) or len(indices) % 3 or max(indices) >= len(vertices):
        raise ValueError('Invalid native triangle mesh')
    if not all(math.isfinite(v) for point in vertices + normals for v in point):
        raise ValueError('Nonfinite native output')
    if not all(abs(sum(v * v for v in normal) - 1) < 1e-4 for normal in normals):
        raise ValueError('Nonunit native normal')
    contours = {}
    for offset in CONTOUR_OFFSETS:
        pointer, count = machine.read_words(OBJECT + offset + 8, 2)
        if count > MAX_ARRAY_ITEMS:
            raise ValueError('Contour limit')
        contours[hex(offset)] = list(struct.iter_unpack('<fff', machine.u.mem_read(pointer, count * POINT_BYTES))) if count else []
    return {'vertices': vertices, 'normals': normals, 'indices': indices, 'contours': contours,
            'parameters': parameters, 'axis': axis, 'tip': tip,
            'bounds': [[min(v[i] for v in vertices), max(v[i] for v in vertices)] for i in range(3)],
            'steps': machine.steps, 'native_entries': dict(machine.entries),
            'mock_calls': {hex(a): n for a, n in Counter(machine.mock_calls).items()}}


def fixtures(parameters):
    length = parameters['ArrowHeadLength']
    yield 'straight', [(0, 0, 0), (0, 70, 0)], (0, 70 + length, 0), parameters
    for name, turn, mirror in (('right90', math.pi / 2, 1), ('left90', math.pi / 2, -1),
                               ('right135', math.pi * 0.75, 1), ('uturn', math.pi, 1)):
        axis = [(0, 0, 0), (0, 40, 0)]
        for i in range(1, 13):
            angle = turn * i / 12
            axis.append((mirror * 30 * (1 - math.cos(angle)), 40 + 30 * math.sin(angle), 0))
        x, y, z = axis[-1]
        dx, dy = mirror * math.sin(turn), math.cos(turn)
        axis.append((x + dx * 20, y + dy * 20, z))
        yield name, axis, (axis[-1][0] + dx * length, axis[-1][1] + dy * length, z), parameters
    for name, key, value in (('height8', 'ArrowHeight', 8), ('bevel2', 'ArrowBevelRadius', 2)):
        changed = dict(parameters, **{key: value})
        yield name, [(0, 0, 0), (0, 70, 0)], (0, 70 + length, 0), changed


def check_reference(results):
    """Independent numeric observations for the reviewed KDK profile, not a port
    of the native builder. Keep degenerate native faces intact for comparison.
    """
    straight = results['straight']
    assert straight['parameters'] == {
        'ArrowLineWidth': 12, 'ArrowHeadWidth': 24, 'ArrowHeadLength': 42,
        'ArrowHeight': 4, 'ArrowBevelRadius': 1}
    assert len(straight['vertices']) == 54 and len(straight['indices']) == 210
    for actual, expected in zip(straight['bounds'], ((-12, 12), (-1, 111.038475), (-4, 1))):
        assert all(math.isclose(a, b, abs_tol=1e-4) for a, b in zip(actual, expected))
    assert len(straight['contours']['0x28']) == 17
    assert len(straight['contours']['0x48']) == 7
    upper_tip = max(p[1] for p in straight['contours']['0xa8'])
    assert math.isclose(upper_tip, 108.359947, abs_tol=1e-4)
    assert results['height8']['bounds'][2] == [-8, 1]
    assert results['bevel2']['bounds'][2] == [-4, 2]
    assert math.isclose(results['bevel2']['bounds'][1][1], 110.076950, abs_tol=1e-4)
    right, left = results['right90'], results['left90']
    assert len(right['vertices']) == len(left['vertices']) == 132
    assert len(right['indices']) == len(left['indices']) == 600
    a = sorted((-p[0], p[1], p[2]) for p in right['vertices'])
    b = sorted(tuple(p) for p in left['vertices'])
    assert all(math.isclose(x, y, abs_tol=1e-4) for p, q in zip(a, b) for x, y in zip(p, q))
    for result in results.values():
        degenerate, reversed_faces, volume = 0, 0, 0.0
        for i in range(0, len(result['indices']), 3):
            ids = result['indices'][i:i + 3]
            a, b, c = [result['vertices'][j] for j in ids]
            u, v = [b[j] - a[j] for j in range(3)], [c[j] - a[j] for j in range(3)]
            normal = (u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0])
            if sum(x * x for x in normal) < 1e-10:
                degenerate += 1
            elif sum(normal[j] * sum(result['normals'][k][j] for k in ids) for j in range(3)) < 0:
                reversed_faces += 1
            volume += sum(a[j] * normal[j] for j in range(3)) / 6
        assert reversed_faces == 0
        result['mesh_checks'] = {'degenerate_faces': degenerate, 'faces_against_normals': reversed_faces,
                                 'signed_volume_sum': volume}
    assert math.isclose(right['mesh_checks']['signed_volume_sum'], left['mesh_checks']['signed_volume_sum'], abs_tol=1e-6)


def export_obj(path, result):
    lines = ['# Native P5092 mesh on a synthetic axis; coordinates X/Y/Z-up unchanged.']
    lines += ['v %.9g %.9g %.9g' % tuple(point) for point in result['vertices']]
    lines += ['vn %.9g %.9g %.9g' % tuple(point) for point in result['normals']]
    for a, b, c in zip(*[iter(result['indices'])] * 3):
        lines.append(f'f {a+1}//{a+1} {b+1}//{b+1} {c+1}//{c+1}')
    path.write_text('\n'.join(lines) + '\n')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('pathfinder', type=Path)
    parser.add_argument('kdx', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    elf = SavedELF(args.pathfinder, PATHFINDER_SHA256)
    check_image(elf)
    profile = geometry_profile(args.kdx.read_bytes(), args.kdx.name)
    parameters = {key: float(profile['settings'][key]['value']) for key in (
        'ArrowLineWidth', 'ArrowHeadWidth', 'ArrowHeadLength', 'ArrowHeight', 'ArrowBevelRadius')}
    args.output.mkdir(parents=True, exist_ok=False)
    results = {}
    for name, axis, tip, settings in fixtures(parameters):
        result = build(elf, axis, tip, settings)
        export_obj(args.output / (name + '.obj'), result)
        results[name] = result
        print(name, len(result['vertices']), 'vertices', len(result['indices']) // 3, 'triangles', result['bounds'])
    check_reference(results)
    print('Native geometry numeric reference checks passed')
    (args.output / 'geometry.json').write_text(json.dumps({
        'sha256': elf.sha256, 'pinned_words': len(PINNED_WORDS), 'profile': profile,
        'global_plane_normal': [0, 0, 1], 'fixtures': results,
        'scope': 'Synthetic axes, raw profile dimensions, mocked C runtime/ABI/strings; no stock camera, PSF, GL, process or material initialization.'
    }, indent=2) + '\n')


if __name__ == '__main__':
    main()
