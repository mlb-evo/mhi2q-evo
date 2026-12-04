"""Actual native name worker; SDK request and boot clock mocked, no HU access."""
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
source = (ROOT / 'src/hook_btstack/bt_wireless_runtime.h').read_text()
start = source.index('static struct brn_request bw_name_initial,')
end = source.index('static void bt_wireless_runtime_poll(', start)
with tempfile.TemporaryDirectory(prefix='bt-name-worker-') as name:
    work = Path(name)
    (work / 'bt_name_worker_under_test.h').write_text(source[start:end])
    subprocess.run([os.environ.get('CC', 'cc'), '-std=c99', '-Wall', '-Wextra', '-Werror',
                    '-fsanitize=address,undefined', '-I' + str(work),
                    str(ROOT / 'tests/bt_remote_name_worker_test.c'),
                    str(ROOT / 'src/common/async_log.c'), '-pthread',
                    '-o', str(work / 'test')], check=True)
    subprocess.run([str(work / 'test')], check=True, timeout=10)
