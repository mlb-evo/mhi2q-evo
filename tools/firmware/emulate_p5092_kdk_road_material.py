#!/usr/bin/env python3
"""Saved P5092 road material selection, uniform-name decoder and common light.

Only local ARM Unicorn. Material lookup, stream and uniform receivers are mocks.
No GL context, shader execution, PSF or head-unit connection.
"""
from pathlib import Path
import math
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.emulate_p5092_kdk_input import OBJECT, INPUT, OUTPUT
from tools.firmware.emulate_p5092_kdk_road import RoadMachine
from tools.firmware.emulate_p5092_kdk_material import (
    MATERIAL, MATERIAL_TABLE, LOCATION_CALLBACK, FLOAT_CALLBACK, VEC2_CALLBACK,
    VEC3_CALLBACK, MATERIAL_REFERENCE, STREAM, STREAM_TABLE, READ_CALLBACK,
    NEW_ARRAY, floats,
)
from tools.firmware.emulate_p5092_kdk_render_inputs import check

SELECT_MATERIAL = 0x1380CE4
LOOKUP_MATERIAL = 0x84F1F8
HAS_COLORS_CALLBACK = INPUT + 0x1100
MESH = INPUT + 0x800
MESH_TABLE = INPUT + 0x900
PROPERTIES_FADE = 0xB
COMMON_UNIFORMS = 0x1380A38
DECODE_NAMES = 0x854C6C
DELETE = 0x6F248
WORDS = {
    SELECT_MATERIAL: 0xE92D41F0, 0x1380D10: 0xE12FFF32,
    0x1380D20: 0xE5D6300B, 0x1380F38: 0xE5D6300B,
    COMMON_UNIFORMS: 0xE92D45F0, 0x1380AE4: 0xEBD352B9,
    0x1380BA8: 0xE3432E4C, 0x1380BB4: 0xE3433F4C,
    0x854CB4: 0xE7C49005, 0x854D44: 0xE1560003,
}


def cstring(m, address):
    return bytes(m.u.mem_read(address, 128)).split(b'\0', 1)[0].decode('ascii')


def selection(elf):
    check(elf, WORDS)
    cases = []
    for colors in (False, True):
        for fade in (False, True):
            m = RoadMachine(elf)
            m.words(MESH, MESH_TABLE)
            m.words(MESH_TABLE + 0x3C, HAS_COLORS_CALLBACK)
            m.u.mem_write(INPUT + PROPERTIES_FADE, bytes([fade]))
            m.mocks[HAS_COLORS_CALLBACK] = lambda: m.ret(int(colors))
            found = []

            def lookup():
                found.append(cstring(m, m.args()[2]))
                # Stop at the mocked material provider. Nothing after lookup is
                # claimed by this selection-only probe.
                m.u.emu_stop()

            m.mocks[LOOKUP_MATERIAL] = lookup
            try:
                m.execute(SELECT_MATERIAL, OBJECT, 0, MESH, INPUT)
            except ValueError as error:
                if str(error) != 'Geometry instruction budget exceeded' or not found or m.u.reg_read(m.pc) != LOOKUP_MATERIAL:
                    raise
            expected = ('VertexColor' if colors else 'Color') + ('Fadeout' if fade else 'Fog') + 'Lighting'
            assert found == [expected]
            cases.append({'has_vertex_colors': colors, 'properties_fade_byte': fade,
                          'material': found[0]})
    return cases


def native_names(elf, payload):
    check(elf, WORDS)
    m = RoadMachine(elf)
    m.words(STREAM, STREAM_TABLE)
    m.words(STREAM_TABLE + 8, READ_CALLBACK)
    m.words(OUTPUT, 0, 0)
    m.mocks[NEW_ARRAY] = m.allocate
    m.mocks[DELETE] = lambda: m.ret()

    def read():
        stream, pointer, count, actual = m.args()
        assert stream == STREAM and count == len(payload)
        m.u.mem_write(pointer, payload)
        m.words(actual, count)
        m.ret(0)

    m.mocks[READ_CALLBACK] = read
    m.execute(DECODE_NAMES, STREAM, OUTPUT, OUTPUT + 4, len(payload))
    pointer, count = m.read_words(OUTPUT, 2)
    decoded = bytes(m.u.mem_read(pointer, len(payload) + 1))
    assert decoded[-1:] == b'\0'
    return decoded, count


def common_uniforms(elf, fog_start, fog_end, fog_bgr, light):
    check(elf, WORDS)
    m = RoadMachine(elf)
    names, output = {}, {}
    m.words(OBJECT, MATERIAL)
    m.words(MATERIAL, MATERIAL_TABLE, 100)  # Synthetic retained reference.
    m.words(MATERIAL + 0x74, MATERIAL)
    pointer_vec3 = VEC3_CALLBACK + 0x100
    for offset, callback in ((0, LOCATION_CALLBACK), (4, LOCATION_CALLBACK),
                             (8, FLOAT_CALLBACK), (0x18, VEC2_CALLBACK),
                             (0x20, pointer_vec3), (0x24, VEC3_CALLBACK)):
        m.words(MATERIAL_TABLE + offset, callback)

    def reference():
        target = m.args()[0]
        m.words(target, MATERIAL, 0, 0, 0)
        m.ret(target)

    def location():
        key = len(names) + 1
        names[key] = cstring(m, m.args()[1])
        m.ret(key)

    def receive(count):
        obj, key, first, second = m.args()
        assert obj == MATERIAL
        words = [first, second, *m.read_words(m.u.reg_read(m.sp), 1)][:count]
        output[names[key]] = list(struct.unpack('<' + 'f' * count, struct.pack('<' + 'I' * count, *words)))
        m.ret()

    def receive_pointer():
        output[names[m.args()[1]]] = floats(m, m.args()[2], 3)
        m.ret()

    m.mocks.update({MATERIAL_REFERENCE: reference, LOCATION_CALLBACK: location,
        FLOAT_CALLBACK: lambda: receive(1), VEC2_CALLBACK: lambda: receive(2),
        VEC3_CALLBACK: lambda: receive(3), pointer_vec3: receive_pointer})
    m.floats(INPUT, fog_start, fog_end)
    m.u.mem_write(INPUT + 8, bytes(fog_bgr))
    m.floats(INPUT + 0x40, *light)
    m.execute(COMMON_UNIFORMS, OBJECT, INPUT)
    norm = math.sqrt(sum(x * x for x in light))
    expected = {'u_fogStart': [-1 / (fog_end - fog_start)],
                'u_fogEnd': [fog_end / (fog_end - fog_start)],
                'u_fogColor': [x / 255 for x in reversed(fog_bgr)],
                'u_lightVec': [-x / norm for x in light], 'u_ambient': [0.2, 0.8]}
    assert output.keys() == expected.keys()
    for name, values in expected.items():
        assert len(output[name]) == len(values)
        assert all(math.isclose(a, b, abs_tol=1e-6) for a, b in zip(output[name], values)), name
    return output


def vertex_inputs(elf):
    """Original no-color/no-UV mesh declaration prefix, synthetic GPU receiver."""
    from tools.firmware.emulate_p5092_kdk_render_inputs import (
        CONTEXT, CONTEXT_TABLE, DEVICE, DEVICE_TABLE, GET_DEVICE, CREATE_BUFFER,
        VERTEX_ADD, BINDING_ADD,
    )
    check(elf, {0x1381E08: 0xE92D4FF0, 0x1381EDC: 0xE58D600C,
                0x1381EE0: 0xEBB3B5DD, 0x1381FB8: 0xE3A01001,
                0x1381FD8: 0xEBB3B59F})
    m = RoadMachine(elf)
    m.words(CONTEXT, CONTEXT_TABLE)
    m.words(CONTEXT_TABLE + 0x44, GET_DEVICE)
    m.words(DEVICE, DEVICE_TABLE)
    m.words(DEVICE_TABLE, CREATE_BUFFER)
    m.words(MESH, MESH_TABLE)
    array = INPUT + 0x600
    data = INPUT + 0x700
    get_array = INPUT + 0x1400
    m.words(array + 8, data, 9)
    # Native mesh virtual +0x20 is positions, +0x2c is normals.
    for offset in (0x20, 0x2C):
        m.words(MESH_TABLE + offset, get_array)
    m.mocks[get_array] = lambda: m.ret(array)
    m.mocks[GET_DEVICE] = lambda: m.ret(DEVICE)
    declarations, buffers = [], []

    def create_buffer():
        target, device, descriptor, _ = m.args()
        assert device == DEVICE
        buffers.append(list(m.read_words(descriptor + 4, 4)))
        m.words(target, 0, 0, 0, 0)
        m.ret(target)

    class Captured(Exception):
        pass

    def add():
        declaration, semantic, data_type, binding = m.args()
        assert declaration == OBJECT + 0x64
        declarations.append({'semantic': semantic, 'data_type': data_type, 'binding': binding,
                             'extra_stack_words': list(m.read_words(m.u.reg_read(m.sp), 4))})
        if len(declarations) == 2:
            raise Captured()
        m.ret()

    m.mocks.update({CREATE_BUFFER: create_buffer, VERTEX_ADD: add, BINDING_ADD: lambda: m.ret()})
    try:
        m.execute(0x1381E08, OBJECT, CONTEXT, MESH)
    except Captured:
        pass
    assert declarations == [
        {'semantic': 0, 'data_type': 3, 'binding': 0, 'extra_stack_words': [0, 0, 0, 0]},
        {'semantic': 1, 'data_type': 3, 'binding': 1, 'extra_stack_words': [0, 0, 0, 0]}]
    assert len(buffers) == 2 and all(b[1:3] == [36, 12] for b in buffers)
    return {'declarations': declarations, 'buffer_descriptors_after_owner': buffers,
            'scope': 'Stops at second declaration; no index upload, draw or GPU execution.'}
