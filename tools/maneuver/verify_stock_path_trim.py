#!/usr/bin/env python3
"""Compare spatial arrow clipping with saved P5092 ARM, including boundary cases."""
import argparse
import gc
import json
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from tools.firmware.emulate_p5092_kdk_eatup import trim, eatup_request
from tools.firmware.emulate_p5092_kdk_input import PATHFINDER_SHA256
from tools.firmware.inspect_p5092_wireless_path import SavedELF


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('pathfinder', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=False)
    binary = args.output.resolve() / 'path-trim'
    subprocess.run([
        'cc', '-std=c99', '-Wall', '-Wextra', '-Werror', '-fsanitize=address,undefined', '-g',
        str(ROOT / 'tools/maneuver/build_stock_path_trim.c'),
        str(ROOT / 'src/maneuver_render/stock_path_trim.c'), '-lm', '-o', str(binary)
    ], check=True)
    elf = SavedELF(args.pathfinder, PATHFINDER_SHA256)
    cases = {
        'empty': [], 'singleton': [[1, 2, 3]],
        'straight': [[0, 0, 0], [0, 20, 7], [0, 50, 11]],
        'bent': [[0, 0, 0], [30, 40, 99], [30, 50, -20], [20, 50, 1]],
        'duplicate': [[0, 0, 0], [0, 0, 2], [10, 0, 3], [10, 0, 4]],
        'long_connector': [[177, -89, 0], [177, 589, 1],
                           [177.000031, 589.000061, 2], [183, 600, 3]],
        'steep_z': [[-7, 2, -500], [13, 12, 500], [22, -5, 1]],
    }
    results = []
    for name, points in cases.items():
        for front in (False, True):
            for distance in (-1, 0, .01, 10, 19.999, 20, 20.001, 49.999, 50, 60, 70, 100, 677.999, 678, 678.000061, 1000):
                native = trim(elf, points, distance, front)
                words = [int(front), distance, len(points)] + [v for p in points for v in p]
                actual = json.loads(subprocess.run(
                    [str(binary)], input=' '.join(map(str, words)), text=True,
                    capture_output=True, check=True).stdout)
                assert len(actual) == len(native), (name, front, distance, native, actual)
                error = max((abs(a-b) for p, q in zip(actual, native)
                             for a, b in zip(p, q)), default=0)
                assert error < .0001, (name, front, distance, error)
                results.append({'case': name, 'front': front, 'distance': distance,
                                'native': native, 'c': actual, 'max_error': error})
                gc.collect()
    requests = []
    for name, index, fraction, reset, override, previous, expected in (
        ('normal', 101, .25, True, None, (0, 0), (True, 1, .25, 15)),
        ('unchanged', 101, .25, True, None, (1, .25), (False, 1, .25, 15)),
        ('negative_rejected', 99, .5, False, None, (1, .25), (False, 1, .25, 15)),
        ('negative_reset', 99, .5, True, None, (1, .25), (True, 0, 0, 0)),
        ('alternate_flag_0', 101, .25, True, (1, 0, 50), (0, 0), (True, 1, .25, 22.5)),
        ('alternate_flag_1', 101, .25, True, (1, 1, 50), (0, 0), (True, 1, .25, 22.5)),
        ('last_edge', 102, .5, True, None, (0, 0), (True, 2, .5, 45)),
        ('fraction_not_clamped', 101, 1.5, True, None, (0, 0), (True, 1, 1.5, 40)),
    ):
        actual = eatup_request(elf, [10, 20, 30], 100, index, fraction, reset,
                               override, previous)
        assert (actual['changed'], actual['index'], actual['fraction'],
                actual['trim']['distance']) == expected, (name, actual, expected)
        assert actual['trim']['front']
        requests.append({'case': name, 'native': actual})
        gc.collect()
    (args.output / 'verification.json').write_text(json.dumps({
        'pathfinder_sha256': elf.sha256, 'cases': results, 'eatup_requests': requests,
        'scope': 'XY-distance polyline clipping only; no MR matching, PSF, arrow timer or GPU.'
    }, indent=2) + '\n')
    print(len(results), 'prefix/suffix fixtures and', len(requests),
          'EatUp request vectors match saved ARM')


if __name__ == '__main__':
    main()
