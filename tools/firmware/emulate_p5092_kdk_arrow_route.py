#!/usr/bin/env python3
"""Saved native route concatenation, flat height profile, head fitting and 3D arrow.

Synthetic selected entrance/exit axes; no PSF, progress/elevation hints or HU.
All geometry stages execute in local Unicorn; only existing runtime mocks apply.
"""
from pathlib import Path
from tools.firmware.emulate_p5092_kdk_crossing import CrossingMachine
from tools.firmware.emulate_p5092_kdk_road import configure, CONFIG, float_word
from tools.firmware.emulate_p5092_kdk_input import OBJECT, OUTPUT
from tools.firmware.emulate_p5092_kdk_geometry import build as arrow_mesh

CONCATENATE = 0xAE7518
APPLY_HEIGHTS = 0xEA0958
REMOVE_COLLINEAR = 0xEB3AC8
FIT_HEAD = 0xAE6D88
TRIM_END_DISTANCE = 0xEA0540
SEGMENTS = 0x2006000
RECORD_BYTES = 0x88
RESULTS = 0x2004000
CONFIG_LINE_WIDTH = 0xA8
CONFIG_HEAD_LENGTH = 0xBC
CONFIG_HEIGHT = 0xC0
CONFIG_RECORD_HEIGHT_SCALE = 0xCC


def build(elf, profile, roads, entrance, exit):
    settings = profile['settings']
    parameters = {k: float(settings[k]['value']) for k in ('ArrowLineWidth', 'ArrowHeadWidth', 'ArrowHeadLength', 'ArrowHeight', 'ArrowBevelRadius')}
    machine = CrossingMachine(elf)
    configure(machine, profile, 4, 1, False, 3)
    machine.point_array(OBJECT, [])
    machine.words(OBJECT + 0x2C, CONFIG)
    machine.words(OBJECT + 0x6C, SEGMENTS, 2, 2)
    for offset, value in ((CONFIG_LINE_WIDTH, parameters['ArrowLineWidth']),
                          (CONFIG_HEAD_LENGTH, parameters['ArrowHeadLength']),
                          (CONFIG_HEIGHT, parameters['ArrowHeight'])):
        machine.floats(CONFIG + offset, value)
    # Zero-level metadata is explicit. Its coefficient has no effect here;
    # the complete nonflat config/route contract remains outside this fixture.
    machine.floats(CONFIG + CONFIG_RECORD_HEIGHT_SCALE, 0)
    axes = [list(reversed(roads[entrance][0])), roads[exit][0]]
    for index, (axis, road_class) in enumerate(zip(axes, (roads[entrance][1], roads[exit][1]))):
        record = SEGMENTS + index * RECORD_BYTES
        machine.point_array(record, axis)
        machine.words(record + 0x54, road_class, 0)
        machine.u.mem_write(record + 0x47, b'\xff')
        machine.u.mem_write(record + 0x4C, b'\xff')
    machine.point_array(OUTPUT, [])
    machine.invoke(CONCATENATE, (OBJECT, 0, 0, OUTPUT), (RESULTS, RESULTS + 4, RESULTS + 8, RESULTS + 12))
    concatenated = machine.point_values(OBJECT)
    # Config's internal default at +0x624 is float 5 (eb239c). Uniform heights
    # use no interpolation branches; this is not an XML sampling option.
    machine.invoke(APPLY_HEIGHTS, (float_word(5), OBJECT, OUTPUT))
    machine.invoke(REMOVE_COLLINEAR, (OBJECT,))
    full_axis = machine.point_values(OBJECT)
    machine.invoke(FIT_HEAD, (OBJECT, OBJECT, 0, len(full_axis) - 1),
                   (float_word(0), RESULTS + 16, OBJECT + 0x20))
    import struct
    tip = list(struct.unpack('<fff', machine.u.mem_read(OBJECT + 0x20, 12)))
    machine.invoke(TRIM_END_DISTANCE, (OBJECT, float_word(parameters['ArrowHeadLength']), 0))
    body = machine.point_values(OBJECT)
    native = arrow_mesh(elf, body, tip, parameters)
    native.update({'body': body, 'concatenated': concatenated, 'full_axis': full_axis,
                   'route_steps': machine.steps})
    return native
