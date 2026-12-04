#!/usr/bin/env python3
"""Compare recovered temporal camera interpolation with saved ARM, including its clock."""
import argparse
import gc
import json
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from tools.firmware.emulate_p5092_kdk_camera_animation import sample, check_clock, renderer_schedule, PROPAL_SHA256
from tools.firmware.emulate_p5092_kdk_input import PATHFINDER_SHA256
from tools.firmware.inspect_p5092_wireless_path import SavedELF


MATRIX_TOLERANCE = 0.0002
SCALE_TOLERANCE = 1e-6


def fixtures():
    source = {'eye': [0, -430, 300], 'target': [0, 0, 0], 'scale': 1}
    destinations = (
        ('yaw90', {'eye': [430, 0, 300], 'target': [0, 0, 0], 'scale': 1}),
        ('translate', {'eye': [230, -130, 300], 'target': [230, 300, 0], 'scale': 1}),
        ('mixed', {'eye': [-120, 300, 600], 'target': [30, 50, 20], 'scale': 1.4}),
        ('opposed', {'eye': [0, 430, 300], 'target': [0, 0, 0], 'scale': 1}),
    )
    for name, destination in destinations:
        for elapsed in (-1, 0, 1, 75, 375, 749, 750, 1125, 1499, 1500, 1600):
            yield name + '_' + str(elapsed), source, destination, 10000, 10000 + elapsed, 1500
    yield 'zero_duration', source, source, 20, 20, 0
    yield 'clock_wrap', source, dict(source, eye=[430, 0, 300]), 0xfffffff0, 32, 1500
    yield ('zero_radius_midpoint', dict(source, eye=[1, 0, 0]),
           dict(source, eye=[-1, 0, 0]), 0, 750, 1500)


def pose_words(pose):
    return pose['eye'] + pose['target'] + [pose['scale']]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('pathfinder', type=Path)
    parser.add_argument('propal', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=False)
    binary = args.output.resolve() / 'camera-animation'
    subprocess.run([
        'cc', '-std=c99', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined', '-g',
        str(ROOT / 'tools/maneuver/build_stock_camera_animation.c'),
        str(ROOT / 'src/maneuver_render/stock_camera_animation.c'),
        str(ROOT / 'src/maneuver_render/stock_resources.c'), '-lm', '-o', str(binary),
    ], check=True)
    elf = SavedELF(args.pathfinder, PATHFINDER_SHA256)
    propal = SavedELF(args.propal, PROPAL_SHA256)
    result = {
        'pathfinder_sha256': elf.sha256,
        'propal_sha256': propal.sha256,
        'clock': check_clock(propal),
        'renderer_schedule': [renderer_schedule(elf, duration, steps)
                              for duration, steps in ((1500, 20), (900, 30), (0, 20))],
        'fixtures': {},
        'scope': ('Two-camera temporal branch; native look-at/scale calls are receivers. '
                  'Path-key generation, native auto-fitting, arrow animation and GPU '
                  'are outside this proof.'),
    }
    for name, source, destination, start, now, duration in fixtures():
        native = sample(elf, source, destination, start, now, duration)
        words = [start, now, duration] + pose_words(source) + pose_words(destination)
        actual = json.loads(subprocess.run(
            [str(binary)], input=' '.join(map(str, words)), text=True,
            capture_output=True, check=True).stdout)
        error = max(abs(x - y) for key in ('eye', 'target')
                    for x, y in zip(native[key], actual[key]))
        assert error < MATRIX_TOLERANCE, (name, error, actual, native)
        assert abs(actual['scale'] - native['scale']) < SCALE_TOLERANCE, name
        assert actual['active'] == native['active'], name
        result['fixtures'][name] = {'native': native, 'c': actual, 'max_error': error}
        gc.collect()
    (args.output / 'verification.json').write_text(json.dumps(result, indent=2) + '\n')
    print(len(result['fixtures']), 'temporal samples and', len(result['clock']),
          'clock vectors match saved ARM;', len(result['renderer_schedule']), 'renderer schedules pass')


if __name__ == '__main__':
    main()
