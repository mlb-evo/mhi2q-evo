#!/usr/bin/env python3
"""Independent literal regressions for saved DM routing; no HU access."""
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from tools.firmware.inspect_p5092_main_mmi import inspect, DM_SHA256
from tools.firmware.inspect_p5092_wireless_path import SavedELF
from tools.firmware.inspect_p5092_loader import plt_import

if len(sys.argv) != 3:
    raise SystemExit('usage: p5092_main_mmi_firmware_test.py LIBAIRPLAY LIBDM_MODMAIN')
report = inspect(Path(sys.argv[1]), Path(sys.argv[2]))
elf = SavedELF(Path(sys.argv[2]), DM_SHA256)
assert report['dm_rgb_source_usage_bit_clear'] == '0x400'
assert report['dm_displayable_availability_queries_screen_visibility'] is False


def branch_target(at):
    word = elf.word(at)
    assert word & 0x0f000000 == 0x0a000000
    displacement = word & 0xffffff
    if displacement & 0x800000:
        displacement -= 0x1000000
    return at + 8 + displacement * 4


# BNE selects the alternative source only if usage bit0x400 is set.
assert elf.word(0x81dcc) == 0xe3130b01
assert elf.word(0x81dd0) == 0x1a000261
assert branch_target(0x81dd0) == 0x8275c
assert plt_import(elf, elf.arm_bl_target(0x81fa4)) == \
    '_ZN14CSurfaceSourceC1ERKP14_screen_window'
for at, name in ((0x43044, 'screen_create_stream'),
                 (0x430bc, 'screen_consume_stream_buffers'),
                 (0x427fc, 'screen_acquire_buffer')):
    assert plt_import(elf, elf.arm_bl_target(at)) == name

# Pin the entire availability function, not just selected instructions. It reads
# kind/source/renderer pointers and contains no external call or visibility query.
expected = (
    0xe5902024, 0xe59f3040, 0xe3520002, 0xe08f3003, 0x03a00001,
    0x012fff1e, 0xe5902018, 0xe3520000, 0x0a000007, 0xe590201c,
    0xe3520000, 0x0a000004, 0xe59f2018, 0xe7930002, 0xe2500000,
    0x13a00001, 0xe12fff1e, 0xe3a00000, 0xe12fff1e,
)
assert tuple(elf.word(0x3b270 + i * 4) for i in range(len(expected))) == expected
assert branch_target(0x3b290) == branch_target(0x3b29c) == 0x3b2b4
assert elf.word(0x3bd40) == 0xe3530002
assert branch_target(0x3bd44) == 0x3bd50
assert elf.word(0x3bda0) == 0xe3a01033
print('P5092 main MMI: RGB stream routing and complete availability instructions passed')
