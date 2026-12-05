#!/usr/bin/env python3
"""Load a saved ExitView EVX configuration through the stock element parsers.

Every EVX element is passed to the native tag dispatcher 0xEB95F8, which
selects the stock parser for its type (size, bool, color, visibility,
position, texture, sizeArray...) and stores the value into the
configuration object. Elements are host objects whose attribute getter
(vtable +8) returns the XML attribute text. SDString, SDLocale, SDChar and
SDStringArray imports are explicit host receivers. Local saved firmware
only; no HU connection.
"""
import struct

from tools.firmware.emulate_p5092_kdk_input import STACK, STOP

DISPATCH = 0xEB95F8
ELEMENT_ATTRIBUTE_SLOT = 8
# SDK imports used by the element parsers (named by their .rel.plt symbols).
SDSTRING_FROM_C, SDSTRING_DTOR, SDSTRING_COPY, SDSTRING_COPY_CTOR = 0x6F734, 0x6FE60, 0x6F6F8, 0x6F038
STRCMP, LOG_ENABLED = 0x7088C, 0x70658
PARSE_FLOAT, PARSE_INT, PARSE_UINT = 0x6F440, 0x70868, 0x6F590
ARRAY_CTOR, ARRAY_SPLIT, ARRAY_AT, ARRAY_COUNT, ARRAY_DTOR = 0x6FB9C, 0x6F95C, 0x6FBE4, 0x6FDF4, 0x6FDDC
CHAR_CTOR, CHAR_ASSIGN, CHAR_DTOR = 0x6FB0C, 0x6F4E8, 0x6FB60
# Host objects: element, its vtable and getter, attribute texts, tag text,
# SDStringArray items, after the emulators' return address.
AREA = STOP + 0x100
ELEMENT, VTABLE, GETTER = AREA, AREA + 0x10, AREA + 0x40
ATTRIBUTES, ATTRIBUTE_BYTES, TAG = AREA + 0x100, 0x80, AREA + 0x800
ITEMS, ITEM_BYTES = AREA + 0x900, 32
DISPATCH_STACK = STACK - 0x100
STEP_LIMIT = 2000000


def _cstr(m, address):
    data = bytearray()
    while True:
        c = m.u.mem_read(address, 1)[0]
        if not c:
            return data.decode('latin1')
        data.append(c)
        address += 1


def load(m, root, config):
    """Parses every named element of the EVX root into config (the object
    the stock parsers write, INPUT in the ExitView emulators)."""
    strings, arrays, current = {}, {}, {}

    def getter():
        name = _cstr(m, m.args()[1])
        if name not in current:
            return m.ret(0)
        at = ATTRIBUTES + ATTRIBUTE_BYTES * list(current).index(name)
        text = current[name].encode() + b'\0'
        if len(text) > ATTRIBUTE_BYTES:
            raise ValueError('EVX attribute too long')
        m.u.mem_write(at, text)
        m.ret(at)

    def from_c():
        target, source = m.args()[:2]
        strings[target] = _cstr(m, source) if source else ''
        m.ret(target)

    def copy():
        target, source = m.args()[:2]
        strings[target] = strings.get(source, '')
        m.ret(target)

    def strcmp():
        a, b = (_cstr(m, x) for x in m.args()[:2])
        m.ret(((a > b) - (a < b)) & 0xFFFFFFFF)

    def parse_float():
        _, source, ok = m.args()[:3]
        try:
            value, good = float(strings[source]), 1
        except ValueError:
            value, good = 0.0, 0
        if ok:
            m.u.mem_write(ok, bytes([good]))
        m.ret(struct.unpack('<I', struct.pack('<f', value))[0])

    def parse_int():
        _, source, ok, radix = m.args()
        try:
            value, good = int(strings[source], radix or 0), 1
        except ValueError:
            value, good = 0, 0
        if ok:
            m.u.mem_write(ok, bytes([good]))
        m.ret(value & 0xFFFFFFFF)

    def array_ctor():
        arrays[m.args()[0]] = []
        m.ret()

    def split():
        source, delimiter, target, _ = m.args()
        arrays[target] = strings[source].split(chr(m.u.mem_read(delimiter, 1)[0]))
        m.ret(len(arrays[target]))

    def array_at():
        array, index = m.args()[:2]
        target = ITEMS + ITEM_BYTES * index
        strings[target] = arrays[array][index]
        m.ret(target)

    def char_ctor():
        target, value = m.args()[:2]
        m.u.mem_write(target, bytes([value & 0xFF]))
        m.ret(target)

    def char_assign():
        target, source = m.args()[:2]
        m.u.mem_write(target, bytes(m.u.mem_read(source, 1)))
        m.ret(target)

    m.mocks.update({
        GETTER: getter, SDSTRING_FROM_C: from_c, SDSTRING_DTOR: lambda: m.ret(),
        SDSTRING_COPY: copy, SDSTRING_COPY_CTOR: copy, STRCMP: strcmp,
        LOG_ENABLED: lambda: m.ret(0), PARSE_FLOAT: parse_float, PARSE_INT: parse_int,
        PARSE_UINT: parse_int, ARRAY_CTOR: array_ctor, ARRAY_SPLIT: split, ARRAY_AT: array_at,
        ARRAY_COUNT: lambda: m.ret(len(arrays[m.args()[0]])), ARRAY_DTOR: lambda: m.ret(),
        CHAR_CTOR: char_ctor, CHAR_ASSIGN: char_assign, CHAR_DTOR: lambda: m.ret(),
    })
    m.words(ELEMENT, VTABLE)
    m.words(VTABLE + ELEMENT_ATTRIBUTE_SLOT, GETTER)
    count = 0
    for element in root:
        if 'name' not in element.attrib:
            continue
        current.clear()
        current.update(element.attrib)
        m.u.mem_write(TAG, element.tag.encode() + b'\0')
        m.words(DISPATCH_STACK, ELEMENT)
        m.u.reg_write(m.sp, DISPATCH_STACK)
        m.u.reg_write(m.lr, STOP)
        for reg, value in zip(m.regs, (config, 0, 0, TAG)):
            m.u.reg_write(reg, value)
        m.u.emu_start(DISPATCH, STOP, count=STEP_LIMIT)
        if m.u.reg_read(m.pc) != STOP:
            raise ValueError('EVX element parser did not return')
        count += 1
    return count
