#!/usr/bin/env python3
"""Recover fixed KDK light defaults/property copy and vertex inputs in saved ARM.

Local Unicorn only, no HU/GL/PSF. Strings and unrelated default arrays are mocks.
Buffer allocation/binding receivers are synthetic; native declaration arguments
and RenderSystem's semantic-name parser execute from hash-pinned saved libraries.
"""
from pathlib import Path
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.emulate_p5092_kdk_road import RoadMachine
from tools.firmware.emulate_p5092_kdk_input import OBJECT, INPUT, OUTPUT, STACK, STOP
from tools.firmware.emulate_p5092_kdk_material import RENDER_SYSTEM_SHA256

DEFAULTS = 0xEB1988
DEFAULTS_END = 0xEB1F44
ARRAY_RESIZE = 0xEB0AA4
STRING_ASSIGN_C = 0x70814
COPY_CONFIG = 0xAA8CE8
CONFIG_LIGHT = 0x44C
SCENE_PROPERTIES = 0xA0
PROPERTIES_LIGHT = 0x40
PREPARE_BUFFERS = 0x137F4EC
DECLARATIONS_END = 0x137F698
VERTEX_ADD = 0x6F65C
BINDING_ADD = 0x6EBF4
CONTEXT, CONTEXT_TABLE = INPUT + 0x800, INPUT + 0x900
DEVICE, DEVICE_TABLE = INPUT + 0xA00, INPUT + 0xB00
GET_DEVICE, CREATE_BUFFER = INPUT + 0xC00, INPUT + 0xD00
RS_NAMES = 0xFE6A8
RS_PARSE_ATTRIBUTE = 0xFDDD8
RS_STRLEN = 0x175D0
RS_COPY = 0x1736C
RS_MEMSET = 0x17A38
RS_ATEXIT = 0x17618
RS_STRING_RESERVE = 0xD15E4
WORDS = {
    0xEB1CF0: 0xED9FBA3E, 0xEB1DF0: 0x3ECCCCCD,
    0xEB1F04: 0xE584746C, 0xEB1F10: 0xE5843464, 0xEB1F34: 0xE5843468,
    0xEB1F20: 0xE5842458, 0xEB1F40: 0xE584745C,
    0xEB60B4: 0xE58DE200, 0xEB60B8: 0xE282E008,
    0xAA8D84: 0xEDC07A38, 0xAA8DF8: 0xEDC07A40,
    0xAAE500: 0xE28430A0, 0xAAE504: 0xE5863018,
    0x137F568: 0xE3A0300C, 0x137F59C: 0xE3A02003,
    0x137F5B0: 0xEBB3C029, 0x137F674: 0xE3A01001,
    0x137F67C: 0xE1A03001, 0x137F694: 0xEBB3BFF0,
}
RS_WORDS = {
    0xFE6FC: 0xEBFFFFCE, 0xFE710: 0xEBFFFFC9,
    0xFDECC: 0xE781310A,
}


def check(elf, words):
    for address, value in words.items():
        if elf.word(address) != value:
            raise ValueError('Changed render input instruction at %#x: %#x' % (address, elf.word(address)))


def floats(m, address, count):
    return list(struct.unpack('<' + 'f' * count, m.u.mem_read(address, count * 4)))


def defaults(elf):
    check(elf, WORDS)
    m = RoadMachine(elf)
    m.mocks[STRING_ASSIGN_C] = lambda: m.ret(m.args()[0])

    def resize():
        target, count, _, _ = m.args()
        # Only unrelated AlternativeCameraPositions array bookkeeping is mocked.
        m.words(target + 8, INPUT + 0x600, count)
        m.ret(target)

    m.mocks[ARRAY_RESIZE] = resize
    from unicorn import UC_HOOK_CODE
    m.u.hook_add(UC_HOOK_CODE, lambda u, a, s, d: u.emu_stop() if a == DEFAULTS_END else None)
    m.u.reg_write(m.sp, STACK)
    m.u.reg_write(m.lr, STOP)
    m.u.reg_write(m.regs[0], OBJECT)
    m.u.emu_start(DEFAULTS, STOP, count=200000)
    assert m.u.reg_read(m.pc) == DEFAULTS_END
    return m, {'lighting': floats(m, OBJECT + CONFIG_LIGHT, 9), 'up': floats(m, OBJECT + 0x440, 3)}


def properties(elf, overrides):
    m, original = defaults(elf)
    offsets = {'LightDirection': (0x44C, 3), 'SpecularLightDirection': (0x458, 3),
               'ArrowAmbientFactor': (0x464, 1), 'ArrowSpecularPower': (0x468, 1),
               'ArrowShininess': (0x46C, 1)}
    # XML parsing is not emulated. Inject reviewed scalar/position parser fields.
    for name, values in overrides.items():
        at, count = offsets[name]
        assert len(values) == count
        m.floats(OBJECT + at, *values)
    m.words(OUTPUT + 0x10C, OBJECT)
    m.execute(COPY_CONFIG, OUTPUT)
    actual = floats(m, OUTPUT + SCENE_PROPERTIES + PROPERTIES_LIGHT, 9)
    assert actual == floats(m, OBJECT + CONFIG_LIGHT, 9)
    return {'defaults': original, 'properties': actual}


def declarations(elf):
    check(elf, WORDS)
    m = RoadMachine(elf)
    m.words(OBJECT + 0x54, CONTEXT)
    m.words(CONTEXT, CONTEXT_TABLE)
    m.words(CONTEXT_TABLE + 0x44, GET_DEVICE)
    m.words(DEVICE, DEVICE_TABLE)
    m.words(DEVICE_TABLE, CREATE_BUFFER)
    m.words(INPUT, INPUT + 0x100, INPUT + 0x124, INPUT + 0x124)
    m.words(INPUT + 0xC, INPUT + 0x200, INPUT + 0x224, INPUT + 0x224)
    records, buffers = [], []
    m.mocks[GET_DEVICE] = lambda: m.ret(DEVICE)

    def create_buffer():
        target, device, descriptor, _ = m.args()
        assert device == DEVICE
        buffers.append(list(m.read_words(descriptor + 4, 4)))
        m.words(target, 0, 0, 0, 0)  # No GPU buffer/refcount object is created.
        m.ret(target)

    def add():
        declaration, semantic, data_type, binding = m.args()
        assert declaration == OBJECT + 0x68
        records.append({'semantic': semantic, 'data_type': data_type, 'binding': binding,
                        'extra_stack_words': list(m.read_words(m.u.reg_read(m.sp), 4))})
        m.ret(0)

    m.mocks.update({CREATE_BUFFER: create_buffer, VERTEX_ADD: add, BINDING_ADD: lambda: m.ret(0)})
    from unicorn import UC_HOOK_CODE
    m.u.hook_add(UC_HOOK_CODE, lambda u, a, s, d: u.emu_stop() if a == DECLARATIONS_END else None)
    m.u.reg_write(m.sp, STACK)
    m.u.reg_write(m.lr, STOP)
    m.u.reg_write(m.regs[0], OBJECT)
    m.u.reg_write(m.regs[1], INPUT)
    m.u.emu_start(PREPARE_BUFFERS, STOP, count=200000)
    assert m.u.reg_read(m.pc) == DECLARATIONS_END and len(records) == len(buffers) == 2
    return {'declarations': records, 'buffer_descriptors_after_owner': buffers}


class RenderSystemMachine(RoadMachine):
    def audit(self, uc, address, size, unused):
        # RenderSystem uses a different PLT range from Pathfinder. Its imported
        # string/memory calls below are explicit mocks; execute() bounds steps.
        if address < 0x17000:
            raise ValueError('Unexpected RenderSystem code address')


def attributes(renderer):
    check(renderer, RS_WORDS)
    m = RenderSystemMachine(renderer)

    def strlen():
        raw = bytes(m.u.mem_read(m.args()[0], 128)).split(b'\0', 1)[0]
        assert len(raw) < 128
        m.ret(len(raw))

    def reserve():
        target, length, _, _ = m.args()
        assert length <= 16  # All five original names fit native inline storage.
        m.ret(target)

    m.mocks.update({RS_STRLEN: strlen, RS_COPY: m.copy, RS_MEMSET: m.fill,
                    RS_ATEXIT: lambda: m.ret(), RS_STRING_RESERVE: reserve})
    m.execute(RS_NAMES)
    result = {}
    for name, location, slot in (('a_position', 3, 0), ('a_normal', 7, 5),
                                 ('a_texCoord', 11, 15), ('a_texCoord1', 13, 16)):
        m.u.mem_write(INPUT, name.encode('ascii') + b'\0')
        m.words(OUTPUT, *([0xFFFFFFFF] * 25))
        m.execute(RS_PARSE_ATTRIBUTE, 0, OUTPUT, INPUT, location)
        assert m.u.reg_read(m.regs[0]) == 1, name
        table = m.read_words(OUTPUT, 25)
        assert table[slot] == location and sum(x != 0xFFFFFFFF for x in table) == 1
        result[name] = {'semantic': slot // 5, 'semantic_index': slot % 5,
                        'synthetic_location': location, 'table_slot': slot}
    return result
