#!/usr/bin/env python3
"""Compare recovered GuidanceView opacity against hash-pinned original ARM."""
import gc
import json
from pathlib import Path
import subprocess
import sys
ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from tools.firmware.emulate_p5092_guidance_blend import sample, check_clock
from tools.firmware.emulate_p5092_kdk_input import PATHFINDER_SHA256
from tools.firmware.emulate_p5092_kdk_camera_animation import PROPAL_SHA256
from tools.firmware.inspect_p5092_wireless_path import SavedELF


def main():
    pathfinder, propal_path, output = map(Path, sys.argv[1:])
    output.mkdir(parents=True, exist_ok=False)
    binary = output.resolve() / 'visibility'
    subprocess.run(['cc', '-std=c99', '-Wall', '-Wextra', '-Werror',
                    '-fsanitize=address,undefined', str(ROOT / 'tools/maneuver/build_stock_visibility.c'),
                    '-o', str(binary)], check=True)
    elf, propal = SavedELF(pathfinder, PATHFINDER_SHA256), SavedELF(propal_path, PROPAL_SHA256)
    fixtures = [(initial, 1000, 1000 + elapsed, 300, appearing)
                for appearing in (0, 1) for initial in (0, 0.4, 1)
                for elapsed in (0, 1, 119, 120, 150, 180, 299, 300, 301)]
    fixtures += [(0.4, 0xfffffff0, 32, duration, appearing)
                 for appearing in (0, 1) for duration in (0, 1, 777, 0xffffffff)]
    fixtures += [(0.4, 1000, 999, 300, appearing) for appearing in (0, 1)]
    data = ''.join(' '.join(map(str, case)) + '\n' for case in fixtures)
    actual = list(map(float, subprocess.run([str(binary)], input=data, text=True,
                     capture_output=True, check=True).stdout.splitlines()))
    assert len(actual) == len(fixtures)
    results = []
    for index, (case, alpha) in enumerate(zip(fixtures, actual)):
        native = sample(elf, *case, mode=index % 3)
        assert abs(native['alpha'] - alpha) < 1e-7, (case, native, alpha)
        assert native['active'] == (native['alpha'] < 1 if case[-1] else native['alpha'] > 0)
        assert native['callback'] == bool(case[-1] and native['alpha'] == 1)
        results.append({'input': case, 'native': native, 'c_alpha': alpha})
        gc.collect()
    report = {'pathfinder_sha256': elf.sha256, 'propal_sha256': propal.sha256,
              'scope': 'Opacity arithmetic after first-tick latch; no mode selection, GPU or lifecycle proof',
              'clock': check_clock(propal), 'fixtures': results}
    (output / 'verification.json').write_text(json.dumps(report, indent=2) + '\n')
    print(len(results), 'opacity samples and', len(report['clock']), 'ThreadHelper clock vectors match ARM')


if __name__ == '__main__':
    main()
