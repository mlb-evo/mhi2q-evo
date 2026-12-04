"""Run the native BT worker marker reader and tick; SDK/liveness mocked."""
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
source = (ROOT / 'src/hook_btstack/bt_wireless_runtime.h').read_text()
start = source.index('static int bt_wireless_runtime_read_small(')
sections = [source[start:source.index('static void *bt_wireless_runtime_reap(', start)]]
with tempfile.TemporaryDirectory(prefix='bt-native-gate-', dir='/private/tmp') as name:
    work = Path(name)
    (work / 'bt_runtime_tick_under_test.h').write_text('\n'.join(sections))
    subprocess.run([os.environ.get('CC', 'cc'), '-std=c99', '-Wall', '-Wextra', '-Werror',
                    '-fsanitize=address,undefined', '-I' + str(work),
                    str(ROOT / 'tests/bt_native_start_gate_test.c'),
                    str(ROOT / 'src/common/iap2/iap2_carplay_control.c'),
                    str(ROOT / 'src/common/iap2/iap2_control_codec.c'),
                    str(ROOT / 'src/common/async_log.c'),
                    '-pthread',
                    '-o', str(work / 'test')], check=True)
    subprocess.run([str(work / 'test'), str(work)], check=True)
print('BT bootstrap metadata reader: exact bytes, capacity, symlink and non-file rejection PASS')
