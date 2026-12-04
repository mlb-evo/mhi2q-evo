"""Actual no-spawn worker and CarPlay tick; SDK/channel boundaries mocked."""
import os
from pathlib import Path
import subprocess
import tempfile
ROOT = Path(__file__).resolve().parents[1]
source = (ROOT / 'src/hook_btstack/bt_wireless_runtime.h').read_text()
parts = []
for first, last in (
        ('static void bt_wireless_runtime_poll(', 'static unsigned bt_wireless_runtime_build_identity('),
        ('static void bt_wireless_runtime_tick(', 'static void bt_wireless_runtime_report(')):
    start = source.index(first)
    parts.append(source[start:source.index(last, start)])
with tempfile.TemporaryDirectory(prefix='bt-unified-') as name:
    work = Path(name)
    (work / 'bt_unified_worker_under_test.h').write_text('\n'.join(parts))
    subprocess.run([os.environ.get('CC', 'cc'), '-std=c99', '-Wall', '-Wextra', '-Werror',
                    '-fsanitize=address,undefined', '-pthread', '-I' + str(work),
                    str(ROOT / 'tests/bt_unified_start_gate_test.c'),
                    str(ROOT / 'src/common/iap2/iap2_carplay_control.c'),
                    str(ROOT / 'src/common/iap2/iap2_control_codec.c'),
                    str(ROOT / 'src/common/async_log.c'), '-o', str(work / 'test')], check=True)
    subprocess.run([str(work / 'test')], check=True)
print('Unified BT worker/tick: bootstrap ACK is not readiness, endpoint/launch bound START, withdrawal/AP loss PASS (SDK/channel mocked)')
