"""Probe OEM effective arrow width on saved ARM; no HU/process/GPU execution.

Usage: python3 -m tools.firmware.emulate_p5092_kdk_arrow_width LIBRARY OUTPUT_JSON
The minimum-road-width helper is a controlled receiver. This tests width
selection and route ratio, not XML parsing, camera fitting or PSF eligibility.
"""
import json
from pathlib import Path
import struct
import sys

from unicorn import UC_HOOK_CODE
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.emulate_p5092_kdk_input import PATHFINDER_SHA256, OBJECT, OUTPUT
from tools.firmware.emulate_p5092_kdk_road import RoadMachine, CONFIG, float_word

WIDTH_PREPARATION = 0xAAA0FC
MINIMUM_ROAD_WIDTH = 0xACDA80
ROUTE_PREPARATION = 0xAE837C
ROUTE_RATIO_READY = 0xAE843C
ROUTE_CACHE_PREPARE = 0xAE676C
ROUTE_CACHE_RESET = 0xAE5B08
CONFIG_SCALE = 0x04
CONFIG_MAX_WIDTH = 0xA0
CONFIG_BASE_WIDTH = 0xA8
CONFIG_CAMERA_SCALE = 0x490
CAMERA_CURRENT_SCALE = 0x1CC
ARROW_CONFIG = 0x2C
ARROW_RECORD_COUNT = 0x70
ARROW_DIMENSION_FACTOR = 0x3C


def probe(elf):
    results = []
    for road in (11, 12, 16, 18, 30):
        for camera in (.5, 1, 2):
            machine = RoadMachine(elf)
            machine.floats(CONFIG + CONFIG_SCALE, 1.25)
            machine.floats(CONFIG + CONFIG_MAX_WIDTH, 18, 12, 12)
            machine.floats(CONFIG + CONFIG_CAMERA_SCALE, 1)
            machine.floats(OUTPUT + CAMERA_CURRENT_SCALE, camera)
            machine.mocks[MINIMUM_ROAD_WIDTH] = lambda: machine.ret(float_word(road))
            bits = machine.invoke(WIDTH_PREPARATION, (OBJECT, CONFIG, OUTPUT))
            width = struct.unpack('<f', struct.pack('<I', bits))[0]
            restored = struct.unpack('<f', machine.u.mem_read(CONFIG + CONFIG_SCALE, 4))[0]
            assert restored == 1.25
            expected = max(12, min(road, 18))
            ratio = 1 / camera
            if ratio > 1 and expected > 12:
                ratio = max(ratio * 12 / expected, 1)
            expected *= ratio
            assert abs(width - expected) < 1e-5, (width, expected)
            results.append(dict(max_width=18, min_width=12, raw_width=12,
                                road_width=road, camera_scale=camera,
                                effective_width=width, geometry_scale=width / 12))

    # Execute ratio setup; only the preceding route-cache operations are mocked.
    machine = RoadMachine(elf)
    machine.words(OBJECT + ARROW_CONFIG, CONFIG)
    machine.words(OBJECT + ARROW_RECORD_COUNT, 1)
    machine.floats(CONFIG + CONFIG_SCALE, 1.25)
    machine.floats(CONFIG + CONFIG_BASE_WIDTH, 12)
    machine.mocks[ROUTE_CACHE_PREPARE] = lambda: machine.ret(1)
    machine.mocks[ROUTE_CACHE_RESET] = lambda: machine.ret(1)

    def stop(uc, address, size, data):
        if address == ROUTE_RATIO_READY:
            uc.emu_stop()

    machine.u.hook_add(UC_HOOK_CODE, stop)
    try:
        machine.invoke(ROUTE_PREPARATION, (OBJECT, 0, 0, 0), (float_word(18), OUTPUT))
    except ValueError:
        # This bounded instruction window deliberately ends before route building.
        if machine.u.reg_read(machine.pc) != ROUTE_RATIO_READY:
            raise
    assert machine.u.reg_read(machine.pc) == ROUTE_RATIO_READY
    ratio = struct.unpack('<f', machine.u.mem_read(OBJECT + ARROW_DIMENSION_FACTOR, 4))[0]
    assert ratio == 1.5
    assert struct.unpack('<f', machine.u.mem_read(CONFIG + CONFIG_SCALE, 4))[0] == 1.5
    return dict(sha256=elf.sha256, width_function=hex(WIDTH_PREPARATION),
                route_ratio_window='0xae837c..0xae8438', cases=results,
                ratio_effective18_raw12=ratio,
                evidence='Local native ARM execution; minimum-road-width helper controlled',
                field_names='Independently verified native XML name table; not executed here',
                limitations=['XML loader bypassed', 'camera fitting bypassed',
                             'no stock process, GPU or HU execution'])


def main():
    if len(sys.argv) != 3:
        raise SystemExit(__doc__)
    elf = SavedELF(Path(sys.argv[1]), PATHFINDER_SHA256)
    report = probe(elf)
    Path(sys.argv[2]).write_text(json.dumps(report, indent=2) + '\n')
    print('Native effective width: 15 cases and route ratio passed; ' + sys.argv[2])


if __name__ == '__main__':
    main()
