#!/usr/bin/env python3
"""Check the saved material decoder and ArrowRenderable uniform arithmetic.

Native ARM inside local Unicorn only. Streams, heap, material lookup/receivers
and unused buffer preparation are mocks; no graphics driver or shader runs.
"""
import argparse
import hashlib
import json
import math
from pathlib import Path
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.emulate_p5092_kdk_input import PATHFINDER_SHA256, OBJECT, INPUT, OUTPUT
from tools.firmware.emulate_p5092_kdk_geometry import GeometryMachine
from tools.firmware.inspect_p5092_kdk_material import (
    decode_material, decode_payload, MATERIAL_SHA256, SECTION_HEADER,
    TAG_UNIFORM_NAMES, TAG_PROGRAM_BINARY,
)

RENDER_SYSTEM_SHA256 = '6a810b1d53863834c31c75723170c5e6721eb86c524917695ff32a4884fc88e7'
RS_WORDS = {
    0x1C09C: 0xE0841001, 0x1C0BC: 0xEBFFEE0C,
    0x1C0D0: 0xE51F210C, 0x1C0D8: 0xE5823000,
    0x106DC8: 0xE59F3514, 0x106DD4: 0xE58D3000,
    0x107258: 0xE59D104C, 0x10725C: 0xE1A00007,
    0x107260: 0xE1A02009, 0x107264: 0xE1A0300A,
    0x10726C: 0xE12FFF3C,
}
DECODE = 0x854BC4
COPY_SETTINGS = 0x137E340
SET_LIGHT_UNIFORMS = 0x137E9A0
SET_COLOR = 0x137FBFC
MATERIAL_REFERENCE = 0x855F9C
PREPARE_BUFFERS = 0x137F4EC
RECEIVE_COLOR = 0x8553E8
NEW_ARRAY = 0x70100
STREAM = 0x2006000
STREAM_TABLE = 0x2006100
READ_CALLBACK = 0x2010000
MATERIAL = 0x2007000
MATERIAL_TABLE = 0x2007100
LOCATION_CALLBACK = 0x2010100
FLOAT_CALLBACK = 0x2010200
VEC2_CALLBACK = 0x2010300
VEC3_CALLBACK = 0x2010400
MATRIX_CALLBACK = 0x2010500
MAT4 = 0x2008000
NORMAL_MAT4 = 0x2008100
SETTINGS_LIGHT = 0x40
RENDERABLE_MATERIAL = 0x1E8
COLOR_BYTES = 0x24
MESH_COLOR = INPUT + 0x200
MATRIX_SIZE = {'u_modelViewMatrix': 16, 'u_normalMatrix': 16}
WORDS = {
    0x854C3C: 0xE3A03089, 0x854C40: 0xE7D42000, 0x854C44: 0xE0232002,
    0x854C48: 0xE7C42000, 0x854C4C: 0xE2822001, 0x854C54: 0xE0833002,
    0x854C5C: 0xE6EF3073, 0x137EB90: 0xE595A248,
    0x137EBDC: 0xE5952250, 0x137EC0C: 0xEDD57A93,
    0x137FC10: 0xE5D43026, 0x137E408: 0xEDC07A92,
}


def floats(machine, address, count):
    return list(struct.unpack('<' + 'f' * count, machine.u.mem_read(address, count * 4)))


def native_decode(elf, payload):
    m = GeometryMachine(elf)
    m.mocks[NEW_ARRAY] = m.allocate
    m.words(STREAM, STREAM_TABLE)
    m.words(STREAM_TABLE + 8, READ_CALLBACK)
    m.words(OUTPUT, 0)
    reads = []

    def read():
        source, target, count, actual = m.args()
        assert source == STREAM and count == len(payload)
        m.u.mem_write(target, payload)
        m.words(actual, count)
        reads.append(count)
        m.ret(0)

    m.mocks[READ_CALLBACK] = read
    m.execute(DECODE, STREAM, OUTPUT, len(payload))
    assert m.u.reg_read(m.regs[0]) == len(payload) and reads == [len(payload)]
    pointer, = m.read_words(OUTPUT, 1)
    assert m.u.mem_read(pointer + len(payload), 1) == b'\0'
    result = bytes(m.u.mem_read(pointer, len(payload)))
    assert result == decode_payload(payload)
    return result


def native_uniforms(elf):
    m = GeometryMachine(elf)
    m.words(MATERIAL, MATERIAL_TABLE, 100)
    m.words(OBJECT + RENDERABLE_MATERIAL, MATERIAL)
    for offset, callback in ((0, LOCATION_CALLBACK), (8, FLOAT_CALLBACK),
                             (0x18, VEC2_CALLBACK), (0x20, VEC3_CALLBACK), (0x40, MATRIX_CALLBACK)):
        m.words(MATERIAL_TABLE + offset, callback)
    names, output = {}, {}

    def name_at(pointer):
        data = bytearray()
        for index in range(128):
            byte = bytes(m.u.mem_read(pointer + index, 1))
            if byte == b'\0':
                return data.decode('ascii')
            data += byte
        raise ValueError('Unterminated native uniform name')

    def reference():
        target = m.args()[0]
        m.words(target, MATERIAL, 0, 0, 0)
        m.ret(target)

    def location():
        obj, pointer, _, _ = m.args()
        assert obj == MATERIAL
        key = len(names) + 1
        names[key] = name_at(pointer)
        m.ret(key)

    def receive(kind):
        obj, key, value, other = m.args()
        assert obj == MATERIAL
        name = names[key]
        if kind == 'float':
            values = list(struct.unpack('<f', struct.pack('<I', value)))
        elif kind == 'vec2':
            values = list(struct.unpack('<ff', struct.pack('<II', value, other)))
        else:
            values = floats(m, value, 3 if kind == 'vec3' else MATRIX_SIZE[name])
        if name in output:
            raise ValueError('Duplicate uniform write')
        output[name] = values
        m.ret(0)

    m.mocks.update({MATERIAL_REFERENCE: reference, LOCATION_CALLBACK: location,
        FLOAT_CALLBACK: lambda: receive('float'), VEC2_CALLBACK: lambda: receive('vec2'),
        VEC3_CALLBACK: lambda: receive('vec3'), MATRIX_CALLBACK: lambda: receive('matrix')})
    model = [float(i) for i in range(1, 17)]
    normal = [float(i) for i in range(21, 37)]
    m.floats(MAT4, *model)
    m.floats(NORMAL_MAT4, *normal)
    # Deliberately synthetic, unequal vectors/parameters; these are not defaults.
    m.floats(INPUT + SETTINGS_LIGHT, 0, 3, 4, 2, 0, 0, 0.25, 0.5, 24)
    m.execute(COPY_SETTINGS, OBJECT, INPUT)
    m.execute(SET_LIGHT_UNIFORMS, OBJECT, MAT4, NORMAL_MAT4)

    def color():
        obj, values, _, _ = m.args()
        assert obj == MATERIAL
        output['u_color'] = floats(m, values, 4)
        m.ret(0)

    m.mocks[PREPARE_BUFFERS] = lambda: m.ret(0)
    m.mocks[RECEIVE_COLOR] = color
    m.u.mem_write(MESH_COLOR + COLOR_BYTES, bytes([222, 138, 82]))
    m.execute(SET_COLOR, OBJECT, MESH_COLOR)
    expected = {'u_modelViewMatrix': model, 'u_normalMatrix': normal,
        'u_lightVec': [0, -0.6, -0.8], 'u_specularLightDirection': [1, 0, 0],
        'u_ambient': [0.25, 0.75], 'u_shininess': [24],
        'u_specularColor': [0.5, 0.5, 0.5], 'u_color': [82 / 255, 138 / 255, 222 / 255, 1]}
    assert output.keys() == expected.keys()
    for name, values in expected.items():
        assert all(math.isclose(a, b, abs_tol=1e-6) for a, b in zip(output[name], values)), name
    return output


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('pathfinder', type=Path)
    parser.add_argument('render_system', type=Path)
    parser.add_argument('material', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    elf = SavedELF(args.pathfinder, PATHFINDER_SHA256)
    for address, expected in WORDS.items():
        if elf.word(address) != expected:
            raise ValueError('Changed material instruction at %#x' % address)
    renderer = SavedELF(args.render_system, RENDER_SYSTEM_SHA256)
    for address, expected in RS_WORDS.items():
        if renderer.word(address) != expected:
            raise ValueError('Changed program-binary dispatch at %#x' % address)
    assert renderer.string(0x1B68C4) == 'glProgramBinary'
    assert renderer.word(0x1EE918) == 0x1F1748
    material = args.material.read_bytes()
    if hashlib.sha256(material).hexdigest() != MATERIAL_SHA256:
        raise ValueError('Unsupported material')
    decoded = decode_material(material)
    cases = {'literal': bytes.fromhex('89 8b 8e 70 8f')}
    for section in decoded['sections']:
        if section['tag'] in (TAG_UNIFORM_NAMES, TAG_PROGRAM_BINARY):
            start, size = section['offset'], section['size']
            cases['section_' + str(section['tag'])] = material[start + SECTION_HEADER.size:start + size]
    lengths = {}
    for name, payload in cases.items():
        result = native_decode(elf, payload)
        if name == 'literal':
            assert result == bytes.fromhex('00 01 02 ff 00')
        lengths[name] = len(result)
    bindings = native_uniforms(elf)
    report = {'sha256': elf.sha256, 'pinned_words': len(WORDS), 'native_decode_bytes': lengths,
              'synthetic_uniforms': bindings,
              'renderer_binary_dispatch': {'sha256': renderer.sha256, 'pinned_words': len(RS_WORDS),
                  'symbol': 'glProgramBinary', 'call_va': '0x10726c', 'scope': 'Static dispatch checks only; no GPU call'},
              'scope': 'Native decoder and uniform arithmetic with synthetic receivers/settings; no GPU, program binary execution, recovered GLSL or runtime default claim.'}
    args.output.parent.mkdir(parents=True, exist_ok=True)
    with args.output.open('x') as target:
        json.dump(report, target, indent=2)
        target.write('\n')
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
