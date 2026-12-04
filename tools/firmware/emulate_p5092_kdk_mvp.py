#!/usr/bin/env python3
"""Execute saved RenderSystem transformation setters and u_mvpMatrix dispatch.

ARM/NEON composition, transpose and dirty-state logic run in local Unicorn.
Only two GL entry points are synthetic receivers; no GL context, GPU, HU or
stock process is started. Inputs are explicit column-major fixture matrices.
"""
from pathlib import Path
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from tools.firmware.emulate_p5092_kdk_render_inputs import RenderSystemMachine, check
from tools.firmware.emulate_p5092_kdk_input import OBJECT, INPUT

GOT = 0x1EE200
TRANSFORM_OFFSET = 0x26C
TRANSFORM_INIT = 0xD28E0
SET_PROJECTION = 0xD2BA0
SET_VIEW = 0xD2D24
SET_MODEL = 0xD2D78
COMBINED_OFFSET = 0x108
APPLY_FRAMEWORK = 0xFCE28
PROGRAM_RECORD = INPUT + 0x800
PROGRAM_RECORD_OFFSET = 0x404
PROGRAM_HANDLE_OFFSET = 0xC
PROGRAM_LOCATION_OFFSET = 0x20
PROGRAM_HANDLE = 73
SYNTHETIC_LOCATION = 17
UNRESOLVED_LOCATION = 0xFFFFFFFF
UNIFORM_CALLBACK = INPUT + 0x1100
LOCATION_CALLBACK = INPUT + 0x1200
MATRIX4_SLOT_LITERAL = 0xFD49C
LOCATION_SLOT_LITERAL = 0xFF238
THREAD_FLAG_LITERALS = (0xFD4A0, 0xFF23C)
WORDS = {
    0xD28E0: 0xEEB77A00, 0xD2AEC: 0xE92D4030,
    0xD2B04: 0xEB032C0D, 0xD2B0C: 0xE285CF42,
    0xD2C04: 0xEB032BCD, 0xD2C0C: 0xE285C0C8,
    0xD2BA0: 0xE92D4010, 0xD2D24: 0xE92D4010,
    0xD2D78: 0xE92D4070, 0x19DB40: 0xEC900B10,
    0xFCE70: 0xE2853FDD, 0xFCEF4: 0xEB000825,
    0xFD450: 0xE12FFF36, 0xFF20C: 0xE59F1034,
    0xFF214: 0xE12FFF35, 0xFF248: 0xFFFCC47C,
}


def transpose(values):
    assert len(values) == 16
    return [values[4 * col + row] for row in range(4) for col in range(4)]


def native_mvp(renderer, projection, view, model, location):
    check(renderer, WORDS)
    assert renderer.string(0x1BA67C) == 'u_mvpMatrix'
    m = RenderSystemMachine(renderer)
    transform = OBJECT + TRANSFORM_OFFSET
    m.execute(TRANSFORM_INIT, transform)
    for function, values in ((SET_PROJECTION, projection), (SET_VIEW, view), (SET_MODEL, model)):
        m.floats(INPUT, *transpose(values))
        m.execute(function, transform, INPUT)
    combined = list(struct.unpack('<16f', m.u.mem_read(transform + COMBINED_OFFSET, 64)))

    def global_value(literal, value):
        variable = renderer.word(GOT + renderer.word(literal))
        m.words(variable, value)

    global_value(MATRIX4_SLOT_LITERAL, UNIFORM_CALLBACK)
    global_value(LOCATION_SLOT_LITERAL, LOCATION_CALLBACK)
    # Select the original direct-dispatch branch, bypassing only the worker
    # queue/thread runtime. No composition or matrix-upload arithmetic is mocked.
    for literal in THREAD_FLAG_LITERALS:
        global_value(literal, 0)
    m.words(OBJECT + PROGRAM_RECORD_OFFSET, PROGRAM_RECORD)
    m.words(PROGRAM_RECORD + PROGRAM_HANDLE_OFFSET, PROGRAM_HANDLE)
    m.words(PROGRAM_RECORD + PROGRAM_LOCATION_OFFSET, UNRESOLVED_LOCATION)
    queries, uploads = [], []

    def query():
        program, pointer, _, _ = m.args()
        name = bytes(m.u.mem_read(pointer, 64)).split(b'\0', 1)[0].decode('ascii')
        assert program == PROGRAM_HANDLE and name == 'u_mvpMatrix'
        queries.append({'program': program, 'name': name})
        m.ret(location & 0xFFFFFFFF)

    def upload():
        at, count, transposed, pointer = m.args()
        assert location >= 0 and at == location and count == 1 and transposed == 0
        values = list(struct.unpack('<16f', m.u.mem_read(pointer, 64)))
        uploads.append({'location': at, 'count': count, 'transpose': transposed, 'values': values})
        m.ret()

    m.mocks[LOCATION_CALLBACK] = query
    m.mocks[UNIFORM_CALLBACK] = upload
    m.execute(APPLY_FRAMEWORK, OBJECT)
    assert len(queries) == 1 and len(uploads) == int(location >= 0)
    if uploads:
        assert uploads[0]['values'] == transpose(combined)
    m.execute(APPLY_FRAMEWORK, OBJECT)
    assert len(queries) == 1 and len(uploads) == int(location >= 0)  # Clean state skips upload.
    return {'combined_row_major': combined, 'combined_column_major': transpose(combined),
            'queries': queries, 'uploads': uploads, 'second_apply_skips_clean_matrix': True}
