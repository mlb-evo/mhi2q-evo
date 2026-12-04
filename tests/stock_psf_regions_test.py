"""Bound the same saved P470 road graph into independent synthetic map regions."""
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from tools.firmware.inspect_p5092_psf_roads import (
    FIRST_MASTER_HEADER_BYTES, MASTER_ROW_BYTES, PAGE_DIRECTORY_ROW_BYTES, road_indices,
)


def regional_copy(source, groups, center, path):
    # Keep road payloads and endpoint IDs unchanged. Only the index hints change.
    data = bytearray(source)
    x, y = center
    radius = 1500
    for group in groups:
        directory = group['end'] - len(group['pages']) * PAGE_DIRECTORY_ROW_BYTES
        for index, page in enumerate(group['pages']):
            count = struct.unpack_from('<I', data, page + 8)[0]
            boxes = []
            for i in range(count):
                row = page + FIRST_MASTER_HEADER_BYTES + i * MASTER_ROW_BYTES
                xmin, ymax, xmax, ymin = struct.unpack_from('<4i', data, row)
                box = (max(xmin, x - radius), min(ymax, y + radius),
                       min(xmax, x + radius), max(ymin, y - radius))
                if box[0] > box[2] or box[1] < box[3]:
                    box = (x + 10000, y + 10000, x + 10000, y + 10000)
                struct.pack_into('<4i', data, row, *box)
                boxes.append(box)
            if len(group['pages']) > 1:
                struct.pack_into('<4i', data, directory + index * PAGE_DIRECTORY_ROW_BYTES,
                                 min(b[0] for b in boxes), max(b[1] for b in boxes),
                                 max(b[2] for b in boxes), min(b[3] for b in boxes))
    path.write_bytes(data)


def main(path):
    data = path.read_bytes()
    groups = road_indices(data)
    with tempfile.TemporaryDirectory() as work:
        area = Path(work)
        executable = area / 'provider'
        subprocess.run(['cc', '-D_POSIX_C_SOURCE=200809L', '-std=c99', '-Wall', '-Wextra',
                        '-Werror', '-fsanitize=address,undefined', '-g',
                        'tests/stock_psf_provider_test.c',
                        'src/carplay_manager/navigation/stock_psf.c',
                        'src/carplay_manager/navigation/stock_psf_scene.c',
                        'src/carplay_manager/navigation/map_match.c',
                        'third_party/lzma/LzmaDec.c', '-lm', '-lpthread', '-o', str(executable)],
                       cwd=ROOT, check=True)
        maps = area / 'maps'
        maps.mkdir()
        first = maps / 'North_Basic.psf'
        regional_copy(data, groups, (2679827, 7741232), first)
        # Projected vicinity of the known shared-lane fixture at 55.2213669N/25.4391642E.
        regional_copy(data, groups, (2828706, 7396662), maps / 'South_Basic.psf')
        (maps / 'Broken_Basic.psf').write_bytes(b'bad PSF')
        (maps / 'Alias_Basic.psf').symlink_to(first)
        subprocess.run([executable, maps, 'switch'], check=True)
        shutil.copyfile(first, maps / 'Overlap_Basic.psf')
        subprocess.run([executable, maps, 'overlap'], check=True)


if __name__ == '__main__':
    main(Path(sys.argv[1]))
